/* The decoded-texture store (ps2_vk_texture in ps2_video.c) with same-size
 * replacements: after a file is changed and the packs are read again, the store
 * must hold the new pixels; and a slot given to another texture must not be
 * sampled before its upload.  No
 * window, Vulkan device, or game files.  The linker cannot take ps2_video.c
 * whole, so tools/test_texpacks.py cuts the store out of it, builds, and runs
 * this. */
#include "ps2_runtime.h"
#include "ps2_settings.h"
#include "ps2_texrep.h"
#include <SDL3/SDL.h>
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* What the store's code names outside the parts taken from ps2_video.c. */
typedef struct { VkDescriptorSet set; } hd_gpu;
static int hd_suppress;
static u32 tex_rec_seq;
static const void *ps2_texhd_gpu_none(u32 ref) { (void)ref; return NULL; }
#define ps2_texhd_gpu ps2_texhd_gpu_none
#define ps2_texdump_offer(key, version, rgba, w, h) ((void)0)
static void tex_check_giveup(u32 i) { (void)i; }
static int vk_ready = 1;
#include "texstore.inc"        /* cut from ps2_video.c by test_texpacks.py */

void ps2_log(const char *fmt, ...) { (void)fmt; }
unsigned char *ps2_wic_load(const char *path, unsigned *w, unsigned *h) {
    (void)path; *w = *h = 0; return NULL;
}

/* ps2_settings.c names guest memory; the test has none. */
u8 *ps2_pt[PS2_PT_ENTRIES];
u8 *ps2_ram;
u8 *ps2_spr;
u8   ps2_mmio_r8(u32 a) { (void)a; abort(); }
u16  ps2_mmio_r16(u32 a) { (void)a; abort(); }
u32  ps2_mmio_r32(u32 a) { (void)a; abort(); }
u64  ps2_mmio_r64(u32 a) { (void)a; abort(); }
void ps2_mmio_r128(ps2_reg128 *d, u32 a) { (void)d; (void)a; abort(); }
void ps2_mmio_w8(u32 a, u8 v) { (void)a; (void)v; abort(); }
void ps2_mmio_w16(u32 a, u16 v) { (void)a; (void)v; abort(); }
void ps2_mmio_w32(u32 a, u32 v) { (void)a; (void)v; abort(); }

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static char root[512];

static void set_env(const char *k, const char *v) {
#ifdef _WIN32
    _putenv_s(k, v);
#else
    setenv(k, v, 1);
#endif
}

static void png(const char *rel, int red) {
    char path[1024], dir[1024];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    snprintf(dir, sizeof dir, "%s", path);
    *strrchr(dir, '/') = 0;
    SDL_CreateDirectory(dir);
    SDL_Surface *s = SDL_CreateSurface(16, 16, SDL_PIXELFORMAT_RGBA32);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            u8 *q = (u8 *)s->pixels + y * s->pitch + x * 4;
            q[0] = (u8)red; q[1] = 100; q[2] = 50; q[3] = 128;
        }
    if (!SDL_SavePNG(s, path)) printf("could not write %s: %s\n", path, SDL_GetError());
    SDL_DestroySurface(s);
}

static int settle(void) {
    for (int i = 0; i < 400; i++) {
        if (ps2_texrep_poll(1000u + (unsigned)i) && !ps2_texpack_busy()) return 1;
        SDL_Delay(10);
    }
    return 0;
}

/* What current_texture does for a same-size replacement; returns the slot. */
static u32 decode(void) {
    const u64 key = 0x1234u;
    u32 hash = 0xC0FFEEu;                       /* the game's own pixels */
    u8 px[16 * 16 * 4];
    ps2_texrep_name nm;
    int seen;
    memset(&nm, 0, sizeof nm);
    nm.tex_hash = 0xaaaa;
    nm.clut_hash = 0x1111;
    nm.has_clut = 1;
    nm.bits = 0x13u | (4u << 6) | (4u << 10);   /* T8, 16 x 16 */
    memset(px, 77, sizeof px);
    int id = ps2_texrep_lookup(&nm, 16, 16, &seen);
    if (id >= 0) hash ^= ps2_texrep_apply_same(id, 16, 16, px, 16, 16);
    return ps2_vk_texture(key, hash, px, 16, 16);
}

static int red_of(u32 idx) {
    const u8 *p = ps2_vk_texture_pixels(idx);
    return p ? p[0] : -1;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    snprintf(root, sizeof root, "%s", argv[1]);
    SDL_CreateDirectory(root);
    png("one/aaaa-1111-00001113.png", 200);
    set_env("PS2_TEXREP_DIR", root);
    set_env("PS2_TEXREP_SYNC", "1");
    ps2_settings_defaults(&ps2_cfg);
    ps2_texrep_poll(500);
    ps2_texrep_wanted();
    settle();

    u32 a = decode();
    CHECK(red_of(a) == 200, "first replacement not stored (%d)", red_of(a));
    CHECK(decode() == a, "the same file made a second version");

    SDL_Delay(1100);                            /* a new file time */
    png("one/aaaa-1111-00001113.png", 90);
    ps2_texpack_rescan();
    CHECK(settle(), "the rescan never came");
    u32 b = decode();
    CHECK(red_of(b) == 90, "the store kept the old replacement (%d)", red_of(b));

    /* A slot given to another texture still holds the old owner's GPU image. */
    textures[b].set = (VkDescriptorSet)(uintptr_t)1;
    textures[b].uploaded_gen = (int)textures[b].generation;
    CHECK(tex_set_of(b) == textures[b].set, "an uploaded texture is not sampled");
    tex_empty(b);
    u8 px[16 * 16 * 4];
    memset(px, 7, sizeof px);
    u32 c = ps2_vk_texture(0x9999u, 1u, px, 16, 16);
    CHECK(c == b, "the emptied slot was not reused");
    CHECK(tex_set_of(c) == VK_NULL_HANDLE, "the previous owner's image is sampled");
    textures[c].uploaded_gen = (int)textures[c].generation;
    CHECK(tex_set_of(c) == textures[c].set, "not sampled after its upload");

    printf("texture store test: %s\n", fails ? "FAILED" : "all checks passed");
    return fails ? 1 : 0;
}
