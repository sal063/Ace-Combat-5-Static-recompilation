/* The replacement picture of a movie on the GPU (ps2_movie.c decodes it).  The
 * game draws a movie as 16-pixel strips, each its own small texture; with a
 * replacement every strip samples one large image instead.
 * Included by ps2_video.c, whose Vulkan helpers it uses. */

/* One image per picture, reused once no frame in flight can still show it. */
#define MOVIE_IMAGES (FRAMES_IN_FLIGHT + 2u)

typedef struct {
    VkImage image;
    VkDeviceMemory memory, smem;
    VkImageView view;
    VkDescriptorSet set;
    VkBuffer sbuf;
    void *sptr;
    u32 w, h;
    u32 tag;                    /* the picture it holds, 0: none */
    u32 late_for;               /* a later one it stands in for, or 0 */
    float pic_w, pic_h;         /* the game's picture, in its pixels */
    u64 used;                   /* last frame that drew it */
} movie_image;

static movie_image images[MOVIE_IMAGES];
static u64 movie_frame_no;
static VkSampler movie_sampler;

static int movie_sampler_make(void) {
    VkSamplerCreateInfo ci;
    if (movie_sampler) return 1;
    memset(&ci, 0, sizeof ci);
    ci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    ci.magFilter = ci.minFilter = VK_FILTER_LINEAR;
    ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ci.addressModeU = ci.addressModeV = ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(dev, &ci, NULL, &movie_sampler) == VK_SUCCESS) return 1;
    movie_sampler = VK_NULL_HANDLE;
    return 0;
}

static void image_free(movie_image *m) {
    VkDescriptorSet set = m->set;
    if (m->view) vkDestroyImageView(dev, m->view, NULL);
    if (m->image) vkDestroyImage(dev, m->image, NULL);
    if (m->memory) vkFreeMemory(dev, m->memory, NULL);
    if (m->sbuf) vkDestroyBuffer(dev, m->sbuf, NULL);
    if (m->smem) vkFreeMemory(dev, m->smem, NULL);
    memset(m, 0, sizeof *m);
    m->set = set;
}

static int image_make(movie_image *m, u32 w, u32 h) {
    VkImageCreateInfo ii;
    VkMemoryRequirements req;
    VkMemoryAllocateInfo ai;
    VkImageViewCreateInfo vi;
    image_free(m);
    memset(&ii, 0, sizeof ii);
    ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R8G8B8A8_UNORM;
    ii.extent.width = w;
    ii.extent.height = h;
    ii.extent.depth = 1;
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(dev, &ii, NULL, &m->image) != VK_SUCCESS) {
        m->image = VK_NULL_HANDLE;
        return 0;
    }
    vkGetImageMemoryRequirements(dev, m->image, &req);
    memset(&ai, 0, sizeof ai);
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = find_mem(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(dev, &ai, NULL, &m->memory) != VK_SUCCESS) {
        m->memory = VK_NULL_HANDLE;
        goto fail;
    }
    if (vkBindImageMemory(dev, m->image, m->memory, 0) != VK_SUCCESS) goto fail;
    memset(&vi, 0, sizeof vi);
    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vi.image = m->image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = VK_FORMAT_R8G8B8A8_UNORM;
    vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.layerCount = 1;
    if (vkCreateImageView(dev, &vi, NULL, &m->view) != VK_SUCCESS) {
        m->view = VK_NULL_HANDLE;
        goto fail;
    }
    if (!movie_sampler_make()) goto fail;
    if (m->set) rebind_set_s(m->set, m->view, movie_sampler);
    else m->set = alloc_set_s(m->view, movie_sampler);
    if (!m->set) goto fail;
    if (make_buffer((VkDeviceSize)w * h * 4u, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                    &m->sbuf, &m->smem, &m->sptr) != 0) {
        m->sbuf = VK_NULL_HANDLE;
        m->smem = VK_NULL_HANDLE;
        goto fail;
    }
    m->w = w;
    m->h = h;
    return 1;
fail:
    image_free(m);
    return 0;
}

static movie_image *image_for(VkCommandBuffer cmd, u32 tag) {
    movie_image *m = NULL;
    VkBufferImageCopy region;
    u32 w = 0, h = 0, got = 0;
    for (u32 i = 0; i < MOVIE_IMAGES; i++)
        if (images[i].tag == tag) return &images[i];
    const u8 *px = ps2_movie_borrow(tag, &w, &h, &got);
    if (!px) return NULL;
    for (u32 i = 0; i < MOVIE_IMAGES; i++)
        if (images[i].tag == got) {
            ps2_movie_return();
            images[i].late_for = tag;
            return &images[i];
        }
    for (u32 i = 0; i < MOVIE_IMAGES; i++) {
        if (images[i].used && images[i].used + FRAMES_IN_FLIGHT > movie_frame_no) continue;
        if (!m || images[i].used < m->used) m = &images[i];
    }
    if (!m || ((m->w != w || m->h != h) && !image_make(m, w, h))) {
        ps2_movie_return();
        return NULL;
    }
    memcpy(m->sptr, px, (size_t)w * h * 4u);
    ps2_movie_return();
    m->tag = got;
    m->late_for = got == tag ? 0 : tag;
    barrier(cmd, m->image, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    memset(&region, 0, sizeof region);
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent.width = w;
    region.imageExtent.height = h;
    region.imageExtent.depth = 1;
    vkCmdCopyBufferToImage(cmd, m->sbuf, m->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           1, &region);
    barrier(cmd, m->image, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
    return m;
}

/* Once per frame, outside any render pass: readies the newest movie picture in
 * the list. */
static void movie_pump(VkCommandBuffer cmd) {
    u32 tag = 0, strips = 0;
    float bottom = 0.0f;
    movie_image *m;
    movie_frame_no++;
    for (u32 i = 0; i < rep_ndraws; i++) {
        const vk_draw *d = &rep_draws[i];
        if (!d->movie || d->first > rep_nverts || d->count > rep_nverts - d->first) continue;
        tag = PS2_MOVIE_FRAME(d->movie);
        if (PS2_MOVIE_STRIP(d->movie) >= strips) strips = PS2_MOVIE_STRIP(d->movie) + 1u;
        for (u32 k = 0; k < d->count; k++)
            if (rep_verts[d->first + k].t > bottom) bottom = rep_verts[d->first + k].t;
    }
    if (!tag || bottom < 16.0f) return;
    m = image_for(cmd, tag);
    if (!m) return;
    m->used = movie_frame_no;
    m->pic_w = (float)strips * 16.0f;
    m->pic_h = floorf(bottom);          /* the last row's texel centre is at + 0.5 */
}

/* The image a movie strip samples, or NULL for the game's own.  A strip may be
 * drawn again in later frames (the 2D overlay keeps its list). */
static movie_image *image_of(const vk_draw *d) {
    u32 tag = PS2_MOVIE_FRAME(d->movie);
    if (!d->movie) return NULL;
    for (u32 i = 0; i < MOVIE_IMAGES; i++)
        if (images[i].tag == tag || images[i].late_for == tag) return &images[i];
    return NULL;
}

static VkDescriptorSet movie_set_of(const vk_draw *d) {
    movie_image *m = image_of(d);
    if (!m) return VK_NULL_HANDLE;
    m->used = movie_frame_no;
    return m->set;
}

/* The same for the draw's push constants: the whole picture, clamped. */
static void movie_push(const vk_draw *d, float tex_size[2], float img_size[2], u32 *wrap,
                       u32 *flags) {
    const movie_image *m = image_of(d);
    if (!m) return;
    tex_size[0] = img_size[0] = m->pic_w;
    tex_size[1] = img_size[1] = m->pic_h;
    *wrap = 1u | (1u << 2);
    /* The game samples its strips point by point, which would read the larger
     * image's texels as its own.  Filtered (not bit 19 or 29), and with bit
     * 25's half texel, coordinates map onto the whole image. */
    *flags = (*flags & ~((1u << 19) | (1u << 29))) | (1u << 25);
}

/* Moves the strips' coordinates from their own textures to the whole picture,
 * in the copy of the vertices made for the GPU. */
static void movie_shift(const vk_draw *draws, u32 nd, ps2_vk_vertex *verts, u32 nv) {
    for (u32 i = 0; i < nd; i++) {
        const vk_draw *d = &draws[i];
        if (!image_of(d) || d->first > nv || d->count > nv - d->first) continue;
        for (u32 k = 0; k < d->count; k++)
            verts[d->first + k].s += (float)PS2_MOVIE_STRIP(d->movie) * 16.0f;
    }
}
