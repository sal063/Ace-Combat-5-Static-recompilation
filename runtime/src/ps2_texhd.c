/* Larger replacement textures.  See ps2_texhd.h.
 *
 * Asset states: IDLE (not in memory) -> QUEUED (budget reserved) -> DECODING
 * -> DECODED (pixels waiting for upload) -> RESIDENT (on the GPU) -> IDLE
 * again if evicted.  FAILED is final.  The budget counts GPU bytes, reserved
 * when an asset is queued, so decoded pixels waiting can never exceed it.
 *
 * Retiring (a pack switched off or changed): an asset's slot goes back to a
 * free list and its generation goes up, so old references (kept in the
 * renderer's texture store) stop matching and draw the original.  A slot being
 * decoded or uploaded is only marked, and freed when that finishes. */
#include "ps2_texhd.h"
#include "ps2_settings.h"
#include "ps2_wic.h"

#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ST_IDLE, ST_QUEUED, ST_DECODING, ST_DECODED, ST_RESIDENT, ST_FAILED,
       ST_UPLOADING, ST_FREE };

/* Evict only what has not been drawn for this many frames (about 3 s).  What
 * is on screen is never thrown out to make room, so a scene that needs more
 * than the budget keeps a stable mix of HD and original textures. */
#define EVICT_AGE     180u
#define RETRY_FRAMES  60u
#define STALE_FRAMES  600u            /* queued, but not drawn since */
#define PENDING_CAP   (96u << 20)     /* decoded pixels waiting for upload */

typedef struct {
    u64 file;
    char *path;                       /* owned */
    u32 tag, bucket;
    u16 gen;
    u8 dead;                          /* retired while decoding or uploading */
    u32 png_w, png_h, full_w, full_h, x, y, w, h;
    u32 out_w, out_h, levels, max_scale, flags, variant;
    size_t bytes;
    int state;
    int refused;                      /* counted in over_budget */
    u8 gpu_fails;                     /* GPU allocations that failed */
    u32 last_used, retry_at;
    u8 *pixels;
    void *gpu;
    s32 next_hash, next_job;
    /* From the game's own pixels. */
    u8 *alpha;                        /* w x h plane, if a two-value mask */
    u8 alpha_seen, alpha_mode, alpha_value, alpha_mean, alpha_mask;
    /* PS2_TEXHD_PANEL_FILL: the box, in original texels, and its colour. */
    u16 panel_x, panel_y, panel_w, panel_h, panel_margin;
    u8 panel_set, panel_ok, panel_rgba[4];
    u8 *game_rgb;                     /* PS2_TEXHD_GAME_SHADE: w x h x 3, owned */
    u32 alt;                          /* ps2_texhd_set_alt, or 0 */
} asset;

typedef struct {
    int on;
    u32 x0, y0, x1, y1;               /* in the original's texels, margin included */
    u8 rgba[4];
    const u8 *game_rgb;               /* PS2_TEXHD_GAME_SHADE, or NULL */
} panel_fill;

enum { ALPHA_FILE, ALPHA_PLANE, ALPHA_UNIFORM };

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t work_cv = PTHREAD_COND_INITIALIZER;
static asset *assets;
static u32 nassets;
#define HASH_N 16384u
static s32 heads[HASH_N];
static s32 todo_head = -1, todo_tail = -1, done_head = -1, done_tail = -1;
static void **evicted;
static u32 nevicted;
#define EVICTED_CAP (PS2_TEXHD_MAX_RESIDENT * 2u)
static s32 free_head = -1;
static u32 live_n;
#define TAGS_N 64u
static struct { u32 tag; ps2_texhd_tag_status s; } tags[TAGS_N];
static u32 ntags;

static ps2_texhd_tag_status *tag_locked(u32 tag) {
    for (u32 i = 0; i < ntags; i++)
        if (tags[i].tag == tag) return &tags[i].s;
    if (ntags >= TAGS_N) return NULL;
    tags[ntags].tag = tag;
    return &tags[ntags++].s;
}
static u32 frame_no = 1;
static size_t used_bytes, resident_bytes, peak_bytes, pending_bytes;
static u32 resident_n, committed_n;
static ps2_texhd_status st;
static int worker_state;              /* 0 not started, 1 running, -1 none */

static u32 ref_of(u32 i) { return ((u32)assets[i].gen << 16) | (i + 1u); }

/* The asset a reference names, or NULL if it was retired since. */
static asset *asset_of(u32 ref) {
    u32 i = (ref & 0xFFFFu) - 1u;
    if (!ref || !assets || i >= nassets) return NULL;
    asset *a = &assets[i];
    return a->state != ST_FREE && a->gen == (u16)(ref >> 16) ? a : NULL;
}

static int env_int(const char *name, int fallback) {
    const char *e = getenv(name);
    return e && *e ? atoi(e) : fallback;
}

u32 ps2_texhd_vram_mb;
int ps2_texhd_vram_shared;
u32 ps2_texhd_os_budget_mb;
static u32 pressure_mb;               /* 0: none */

/* Automatic budget. A card with its own memory: all of it but a reserve for
 * the game's render targets, the desktop, and other programs (2 GB or a fifth,
 * whichever is larger), and at most three quarters of what Windows allows this
 * program (the figure games show as "available"). Integrated graphics share
 * the computer's memory: a quarter of what they report, at most 2 GB. 512 MB
 * until the size is known. Pixels are freed once on the GPU, so this is
 * graphics memory only. While memory is short the renderer lowers it further
 * (ps2_texhd_set_pressure_mb). */
int ps2_texhd_auto_budget_mb(void) {
    u32 v = ps2_texhd_vram_mb, mb, reserve;
    if (!v) return 512;
    if (ps2_texhd_vram_shared) {
        mb = v / 4u > 2048u ? 2048u : v / 4u;
    } else {
        reserve = v / 5u > 2048u ? v / 5u : 2048u;
        mb = v > reserve ? v - reserve : 0u;
    }
    if (ps2_texhd_os_budget_mb && mb > ps2_texhd_os_budget_mb / 4u * 3u)
        mb = ps2_texhd_os_budget_mb / 4u * 3u;
    if (mb < 256u) mb = 256u;
    if (mb > 16384u) mb = 16384u;
    return (int)mb;
}

static size_t budget_bytes(void) {
    static int over = -2;
    if (over == -2) over = env_int("PS2_TEXREP_BUDGET_MB", -1);
    int mb = over >= 0 ? over : ps2_cfg.texture_budget_mb;
    if (mb < 0) mb = ps2_texhd_auto_budget_mb();
    u32 p = __atomic_load_n(&pressure_mb, __ATOMIC_RELAXED);
    if (p && (u32)mb > p) mb = (int)p;
    return (size_t)mb << 20;
}

void ps2_texhd_set_pressure_mb(u32 mb) {
    __atomic_store_n(&pressure_mb, mb, __ATOMIC_RELAXED);
}

u32 ps2_texhd_pressure_mb(void) {
    return __atomic_load_n(&pressure_mb, __ATOMIC_RELAXED);
}

static u32 max_scale(void) {
    static int over = -2;
    if (over == -2) over = env_int("PS2_TEXREP_MAX_SCALE", -1);
    int v = over > 0 ? over : ps2_cfg.texture_max_scale;
    return v < 1 ? 1u : v > 8 ? 8u : (u32)v;
}

/* Decode on the render thread, so a test run does not depend on timing. */
static int sync_mode(void) {
    static int v = -1;
    if (v < 0) v = env_int("PS2_TEXREP_SYNC", 0) != 0;
    return v;
}

/* ---- decoding ---------------------------------------------------------- */

/* Half size.  Where a 2x2 block has a fully transparent texel (a cut-out such
 * as a tree), colours are weighted by alpha so that the colour hidden under
 * transparency does not leak into the smaller level.  Elsewhere alpha may be
 * a material value, so it does not weight anything. */
static void halve(const u8 *src, u32 sw, u32 sh, u8 *dst, u32 dw, u32 dh,
                  int mask) {
    for (u32 y = 0; y < dh; y++) {
        u32 y0 = y * 2u, y1 = y0 + 1u < sh ? y0 + 1u : y0;
        if (y0 >= sh) y0 = y1 = sh - 1u;
        for (u32 x = 0; x < dw; x++) {
            u32 x0 = x * 2u, x1 = x0 + 1u < sw ? x0 + 1u : x0;
            if (x0 >= sw) x0 = x1 = sw - 1u;
            const u8 *p[4] = { src + ((size_t)y0 * sw + x0) * 4u,
                               src + ((size_t)y0 * sw + x1) * 4u,
                               src + ((size_t)y1 * sw + x0) * 4u,
                               src + ((size_t)y1 * sw + x1) * 4u };
            u8 *d = dst + ((size_t)y * dw + x) * 4u;
            u32 a = p[0][3] + p[1][3] + p[2][3] + p[3][3];
            int cut = !p[0][3] || !p[1][3] || !p[2][3] || !p[3][3];
            for (int c = 0; c < 3; c++) {
                if (cut && a) {
                    u32 s = p[0][c] * p[0][3] + p[1][c] * p[1][3]
                          + p[2][c] * p[2][3] + p[3][c] * p[3][3];
                    d[c] = (u8)((s + a / 2u) / a);
                } else {
                    d[c] = (u8)((p[0][c] + p[1][c] + p[2][c] + p[3][c] + 2u) / 4u);
                }
            }
            d[3] = (u8)((a + 2u) / 4u);
            if (mask) {
                /* Stay two-valued: the commoner value, 255 on a tie. */
                int opaque = (p[0][3] == 255) + (p[1][3] == 255)
                           + (p[2][3] == 255) + (p[3][3] == 255);
                u8 low = 255;
                for (int k = 0; k < 4; k++)
                    if (p[k][3] < low) low = p[k][3];
                d[3] = opaque >= 2 ? 255 : low;
            }
        }
    }
}

static size_t chain_bytes(u32 w, u32 h, u32 *levels) {
    size_t n = 0;
    u32 l = 0;
    for (;;) {
        n += (size_t)w * h * 4u;
        l++;
        if (w == 1u && h == 1u) break;
        w = w > 1u ? w / 2u : 1u;
        h = h > 1u ? h / 2u : 1u;
    }
    if (levels) *levels = l;
    return n;
}

/* The window in the file's pixels, and its size after the scale limit. */
static void plan(const asset *a, u32 *cx, u32 *cy, u32 *cw, u32 *ch,
                 u32 *halvings, u32 *ow, u32 *oh) {
    u32 x0 = (u32)(((u64)a->x * a->png_w + a->full_w / 2u) / a->full_w);
    u32 y0 = (u32)(((u64)a->y * a->png_h + a->full_h / 2u) / a->full_h);
    u32 x1 = (u32)(((u64)(a->x + a->w) * a->png_w + a->full_w / 2u) / a->full_w);
    u32 y1 = (u32)(((u64)(a->y + a->h) * a->png_h + a->full_h / 2u) / a->full_h);
    if (x1 > a->png_w) x1 = a->png_w;
    if (y1 > a->png_h) y1 = a->png_h;
    if (x0 >= x1) x0 = x1 ? x1 - 1u : 0u;
    if (y0 >= y1) y0 = y1 ? y1 - 1u : 0u;
    *cx = x0; *cy = y0;
    *cw = x1 - x0; *ch = y1 - y0;
    u32 w = *cw, h = *ch, n = 0;
    while (w / 2u >= a->w && h / 2u >= a->h
           && (u64)w > (u64)a->w * a->max_scale) {
        w /= 2u;
        h /= 2u;
        n++;
    }
    *halvings = n;
    *ow = w; *oh = h;
}

/* The game's mask scaled up to ow x oh, bilinear between texel centres: the
 * values the game's own picture gives at those points. */
static void mask_alpha(const asset *a, u8 *img, u32 ow, u32 oh) {
    for (u32 y = 0; y < oh; y++) {
        float v = ((float)y + 0.5f) * (float)a->h / (float)oh - 0.5f;
        if (v < 0.0f) v = 0.0f;
        u32 y0 = (u32)v, y1 = y0 + 1u < a->h ? y0 + 1u : y0;
        float fy = v - (float)y0;
        for (u32 x = 0; x < ow; x++) {
            float u = ((float)x + 0.5f) * (float)a->w / (float)ow - 0.5f;
            if (u < 0.0f) u = 0.0f;
            u32 x0 = (u32)u, x1 = x0 + 1u < a->w ? x0 + 1u : x0;
            float fx = u - (float)x0;
            float t = (float)a->alpha[(size_t)y0 * a->w + x0] * (1.0f - fx)
                    + (float)a->alpha[(size_t)y0 * a->w + x1] * fx;
            float b = (float)a->alpha[(size_t)y1 * a->w + x0] * (1.0f - fx)
                    + (float)a->alpha[(size_t)y1 * a->w + x1] * fx;
            /* Rounded down, so that only a full 255 stays 255. */
            img[((size_t)y * ow + x) * 4u + 3u] = (u8)(t * (1.0f - fy) + b * fy + 0.001f);
        }
    }
}

/* The file as tightly packed RGBA, or NULL. */
static u8 *load_rgba(const char *path, u32 *w, u32 *h) {
    const char *dot = strrchr(path, '.');
    if (dot && (!SDL_strcasecmp(dot, ".jpg") || !SDL_strcasecmp(dot, ".jpeg"))) {
        unsigned iw = 0, ih = 0;
        u8 *px = ps2_wic_load(path, &iw, &ih);
        *w = iw;
        *h = ih;
        return px;
    }
    SDL_Surface *raw = SDL_LoadPNG(path);
    SDL_Surface *img = raw ? SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32) : NULL;
    u8 *px = NULL;
    SDL_DestroySurface(raw);
    if (img && img->w > 0 && img->h > 0 && img->w <= 4096 && img->h <= 4096) {
        px = (u8 *)malloc((size_t)img->w * (size_t)img->h * 4u);
        for (int y = 0; px && y < img->h; y++)
            memcpy(px + (size_t)y * (size_t)img->w * 4u,
                   (const u8 *)img->pixels + (size_t)y * (size_t)img->pitch,
                   (size_t)img->w * 4u);
        if (px) {
            *w = (u32)img->w;
            *h = (u32)img->h;
        }
    }
    SDL_DestroySurface(img);
    return px;
}

/* All mip levels, or NULL.  Runs without the lock: only reads fields that do
 * not change while the asset is queued or being decoded. */
/* The panel box filled with its one colour, in the ow x oh top level of the
 * asset's window. */
static void fill_panel(const asset *a, const panel_fill *pf, u8 *img, u32 ow, u32 oh) {
    u32 x0 = pf->x0 > a->x ? pf->x0 - a->x : 0u, y0 = pf->y0 > a->y ? pf->y0 - a->y : 0u;
    u32 x1 = pf->x1 - a->x < a->w ? pf->x1 - a->x : a->w;
    u32 y1 = pf->y1 - a->y < a->h ? pf->y1 - a->y : a->h;
    x0 = (u32)((u64)x0 * ow / a->w); x1 = (u32)((u64)x1 * ow / a->w);
    y0 = (u32)((u64)y0 * oh / a->h); y1 = (u32)((u64)y1 * oh / a->h);
    for (u32 y = y0; y < y1 && y < oh; y++)
        for (u32 x = x0; x < x1 && x < ow; x++)
            memcpy(img + ((size_t)y * ow + x) * 4u, pf->rgba, 4);
}

/* w x h x 3 floats softened over 3x3 texels, the edges clamped. */
static void soften(const float *src, float *dst, u32 w, u32 h) {
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++)
            for (int c = 0; c < 3; c++) {
                float s = 0.0f;
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        s32 yy = (s32)y + dy, xx = (s32)x + dx;
                        if (yy < 0) yy = 0;
                        if (yy >= (s32)h) yy = (s32)h - 1;
                        if (xx < 0) xx = 0;
                        if (xx >= (s32)w) xx = (s32)w - 1;
                        s += src[((size_t)yy * w + (u32)xx) * 3u + (u32)c];
                    }
                dst[((size_t)y * w + x) * 3u + (u32)c] = s / 9.0f;
            }
}

/* One colour channel of a w x h x 3 plane, bilinear between texel centres, at
 * the centre of pixel x,y of an ow x oh picture. */
static float sample3(const float *p, u32 w, u32 h, u32 ow, u32 oh, u32 x, u32 y, int c) {
    float u = ((float)x + 0.5f) * (float)w / (float)ow - 0.5f;
    float v = ((float)y + 0.5f) * (float)h / (float)oh - 0.5f;
    if (u < 0.0f) u = 0.0f;
    if (v < 0.0f) v = 0.0f;
    u32 x0 = (u32)u, y0 = (u32)v;
    if (x0 >= w) x0 = w - 1u;
    if (y0 >= h) y0 = h - 1u;
    u32 x1 = x0 + 1u < w ? x0 + 1u : x0, y1 = y0 + 1u < h ? y0 + 1u : y0;
    float fx = u - (float)x0, fy = v - (float)y0;
    if (fx > 1.0f) fx = 1.0f;
    if (fy > 1.0f) fy = 1.0f;
    float t = p[((size_t)y0 * w + x0) * 3u + (u32)c] * (1.0f - fx)
            + p[((size_t)y0 * w + x1) * 3u + (u32)c] * fx;
    float b = p[((size_t)y1 * w + x0) * 3u + (u32)c] * (1.0f - fx)
            + p[((size_t)y1 * w + x1) * 3u + (u32)c] * fx;
    return t * (1.0f - fy) + b * fy;
}

/* PS2_TEXHD_GAME_SHADE: each colour channel of the ow x oh picture scaled by
 * the game's softened value over the file's own, both at the game's w x h, so
 * the broad light, shadow, and colour are the game's and only the detail finer
 * than its texels is the file's.  The scale is kept within 1/4..4. */
static void game_shade(const asset *a, const u8 *game, u8 *img, u32 ow, u32 oh) {
    const u32 w = a->w, h = a->h;
    if (!w || !h || ow < w || oh < h) return;
    size_t n = (size_t)w * h * 3u;
    float *g = (float *)malloc(n * sizeof(float) * 4u);
    if (!g) return;
    float *gs = g + n, *f = gs + n, *fs = f + n;
    for (size_t i = 0; i < n; i++) g[i] = (float)game[i];
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++) {
            u32 px0 = (u32)((u64)x * ow / w), px1 = (u32)((u64)(x + 1u) * ow / w);
            u32 py0 = (u32)((u64)y * oh / h), py1 = (u32)((u64)(y + 1u) * oh / h);
            float s[3] = { 0.0f, 0.0f, 0.0f };
            u32 cnt = 0;
            for (u32 yy = py0; yy < py1; yy++)
                for (u32 xx = px0; xx < px1; xx++, cnt++)
                    for (int c = 0; c < 3; c++) s[c] += img[((size_t)yy * ow + xx) * 4u + (u32)c];
            for (int c = 0; c < 3; c++)
                f[((size_t)y * w + x) * 3u + (u32)c] = cnt ? s[c] / (float)cnt : 0.0f;
        }
    soften(g, gs, w, h);
    soften(f, fs, w, h);
    for (u32 y = 0; y < oh; y++)
        for (u32 x = 0; x < ow; x++)
            for (int c = 0; c < 3; c++) {
                float k = (sample3(gs, w, h, ow, oh, x, y, c) + 6.0f)
                        / (sample3(fs, w, h, ow, oh, x, y, c) + 6.0f);
                if (k < 0.25f) k = 0.25f;
                if (k > 4.0f) k = 4.0f;
                u8 *p = img + ((size_t)y * ow + x) * 4u + (u32)c;
                float v = (float)*p * k + 0.5f;
                *p = (u8)(v > 255.0f ? 255.0f : v);
            }
    free(g);
}

static u8 *decode(const asset *a, const panel_fill *pf, int *mean_out, int *suspect_out) {
    u32 cx, cy, cw, ch, halvings, ow, oh;
    u32 fw = 0, fh = 0;
    u8 *file = load_rgba(a->path, &fw, &fh);
    u8 *out = NULL, *top = NULL;
    if (!file || fw != a->png_w || fh != a->png_h) goto done;
    plan(a, &cx, &cy, &cw, &ch, &halvings, &ow, &oh);
    if (ow != a->out_w || oh != a->out_h) goto done;
    top = (u8 *)malloc((size_t)cw * ch * 4u);
    if (!top) goto done;
    for (u32 y = 0; y < ch; y++)
        memcpy(top + (size_t)y * cw * 4u, file + ((size_t)(cy + y) * fw + cx) * 4u,
               (size_t)cw * 4u);
    {
        /* Pack alpha is PS2 alpha, where 128 is opaque, unless the file (or
         * pack.toml) says it is ordinary 0..255 alpha.  PS2-alpha packs often
         * hold 127 for opaque, which must still reach 255: the
         * destination-alpha test tells 254 from 255. */
        const int stated = (a->flags & PS2_TEXHD_FULL_ALPHA) != 0;
        size_t n = (size_t)cw * ch;
        int full = stated;
        if (!(a->flags & PS2_TEXHD_ALPHA_FIXED)) {
            /* The whole file decides, not this window of it. */
            full = ps2_texhd_alpha_full(file, (size_t)fw * fh, stated, NULL, NULL);
        }
        if (!full)
            for (size_t i = 0; i < n; i++) {
                u8 v = top[i * 4u + 3u];
                top[i * 4u + 3u] = v >= 127 ? 255 : (u8)(v * 2);
            }
        /* Found to differ from what the pack states: worth a look.  Only
         * where the file's alpha is used. */
        if (a->alpha_mode == ALPHA_FILE && !(a->flags & PS2_TEXHD_GAME_ALPHA))
            *suspect_out = full != stated;
    }
    free(file);
    file = NULL;
    for (u32 i = 0, w = cw, h = ch; i < halvings; i++, w /= 2u, h /= 2u) {
        u8 *s = (u8 *)malloc((size_t)(w / 2u) * (h / 2u) * 4u);
        if (!s) goto done;
        halve(top, w, h, s, w / 2u, h / 2u, 0);
        free(top);
        top = s;
    }
    if (a->alpha_mode == ALPHA_UNIFORM) {
        for (size_t i = 0; i < (size_t)ow * oh; i++) top[i * 4u + 3u] = a->alpha_value;
    } else if (a->alpha_mode == ALPHA_PLANE) {
        mask_alpha(a, top, ow, oh);
    } else if (a->alpha_seen) {
        u64 sum = 0;
        for (size_t i = 0; i < (size_t)ow * oh; i++) sum += top[i * 4u + 3u];
        *mean_out = (int)(sum / ((size_t)ow * oh));
    }
    if (pf->on) fill_panel(a, pf, top, ow, oh);
    if (pf->game_rgb) game_shade(a, pf->game_rgb, top, ow, oh);
    out = (u8 *)malloc(a->bytes);
    if (!out) goto done;
    memcpy(out, top, (size_t)ow * oh * 4u);
    {
        u8 *src = out;
        u32 w = ow, h = oh;
        for (u32 l = 1; l < a->levels; l++) {
            u8 *dst = src + (size_t)w * h * 4u;
            u32 nw = w > 1u ? w / 2u : 1u, nh = h > 1u ? h / 2u : 1u;
            halve(src, w, h, dst, nw, nh, a->alpha_mask);
            src = dst;
            w = nw;
            h = nh;
        }
    }
done:
    free(top);
    free(file);
    return out;
}

int ps2_texhd_alpha_full(const u8 *rgba, size_t texels, int fallback,
                         u32 *hi_out, u32 *near_out) {
    u32 hi = 0, near = 0;
    for (size_t i = 0; i < texels; i++) {
        u8 v = rgba[i * 4u + 3u];
        hi += v > 128u && v < 255u;
        near += v >= 120u && v <= 128u;
    }
    if (hi_out) *hi_out = hi;
    if (near_out) *near_out = near;
    return hi > near ? 1 : hi || near ? 0 : fallback;
}

/* ---- queues (all with the lock held) ----------------------------------- */

static void push(s32 *head, s32 *tail, u32 i) {
    assets[i].next_job = -1;
    if (*tail >= 0) assets[*tail].next_job = (s32)i;
    else *head = (s32)i;
    *tail = (s32)i;
}

static s32 pop(s32 *head, s32 *tail) {
    s32 i = *head;
    if (i >= 0) {
        *head = assets[i].next_job;
        if (*head < 0) *tail = -1;
    }
    return i;
}

static void release_locked(asset *a, int state) {
    used_bytes -= a->bytes;
    committed_n--;
    a->state = state;
}

/* Back to the free list; the generation change makes old references miss. */
static void free_slot_locked(u32 i) {
    asset *a = &assets[i];
    for (s32 *p = &heads[a->bucket]; *p >= 0; p = &assets[*p].next_hash)
        if (*p == (s32)i) { *p = a->next_hash; break; }
    free(a->alpha);
    free(a->game_rgb);
    SDL_free(a->path);
    u16 gen = (u16)(a->gen + 1u);
    memset(a, 0, sizeof *a);
    a->gen = gen;
    a->state = ST_FREE;
    a->next_job = free_head;
    free_head = (s32)i;
    live_n--;
}

static void unlink_job_locked(s32 *head, s32 *tail, u32 i) {
    s32 prev = -1;
    for (s32 j = *head; j >= 0; prev = j, j = assets[j].next_job) {
        if (j != (s32)i) continue;
        if (prev >= 0) assets[prev].next_job = assets[j].next_job;
        else *head = assets[j].next_job;
        if (*tail == j) *tail = prev;
        return;
    }
}

/* Decodes asset i, which is QUEUED and off the todo queue.  Called with the
 * lock held; drops it while working. */
static void decode_one_locked(u32 i) {
    asset *a = &assets[i];
    a->state = ST_DECODING;
    u64 t0 = SDL_GetTicksNS();
    int file_mean = -1, suspect = 0;
    panel_fill pf = { 0, 0, 0, 0, 0, { 0, 0, 0, 0 }, NULL };
    if (a->flags & PS2_TEXHD_GAME_SHADE) pf.game_rgb = a->game_rgb;
    if ((a->flags & PS2_TEXHD_PANEL_FILL) && a->panel_ok) {
        pf.on = 1;
        pf.x0 = a->panel_x > a->panel_margin ? (u32)a->panel_x - a->panel_margin : 0u;
        pf.y0 = a->panel_y > a->panel_margin ? (u32)a->panel_y - a->panel_margin : 0u;
        pf.x1 = (u32)a->panel_x + a->panel_w + a->panel_margin;
        pf.y1 = (u32)a->panel_y + a->panel_h + a->panel_margin;
        memcpy(pf.rgba, a->panel_rgba, 4);
    }
    pthread_mutex_unlock(&lock);
    u8 *px = decode(a, &pf, &file_mean, &suspect);
    double ms = (double)(SDL_GetTicksNS() - t0) / 1e6;
    pthread_mutex_lock(&lock);
    st.decode_ms += ms;
    if (ms > st.decode_ms_max) st.decode_ms_max = ms;
    if (a->dead) {                    /* retired meanwhile */
        free(px);
        free_slot_locked(i);
        return;
    }
    {
        ps2_texhd_tag_status *t = tag_locked(a->tag);
        if (t && px) {
            t->decoded++;
            t->alpha_suspect += suspect != 0;
            t->alpha_differs += file_mean >= 0
                                && abs(file_mean - (int)a->alpha_mean) > 24;
        }
    }
    if (!px) {
        st.failed++;
        ps2_log("texhd: could not load '%s'", a->path);
        release_locked(a, ST_FAILED);
        return;
    }
    if (file_mean >= 0 && abs(file_mean - (int)a->alpha_mean) > 24) {
        if (st.alpha_differs++ < 40)
            ps2_log("texhd: alpha differs (game mean %u, file mean %d) in '%s'",
                    a->alpha_mean, file_mean, a->path);
    }
    a->pixels = px;
    a->state = ST_DECODED;
    pending_bytes += a->bytes;
    push(&done_head, &done_tail, i);
}

static void *worker_main(void *arg) {
    (void)arg;
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    pthread_mutex_lock(&lock);
    for (;;) {
        while (todo_head < 0 || pending_bytes >= PENDING_CAP)
            pthread_cond_wait(&work_cv, &lock);
        u32 i = (u32)pop(&todo_head, &todo_tail);
        if (frame_no - assets[i].last_used > STALE_FRAMES) {
            release_locked(&assets[i], ST_IDLE);
            continue;
        }
        decode_one_locked(i);
    }
    return NULL;
}

/* ---- budget ------------------------------------------------------------ */

typedef struct { u32 age, index; } victim;

static int victim_cmp(const void *a, const void *b) {
    const victim *x = (const victim *)a, *y = (const victim *)b;
    return x->age < y->age ? 1 : x->age > y->age ? -1 : 0;
}

static void evict_locked(u32 i) {
    asset *a = &assets[i];
    if (nevicted >= EVICTED_CAP) return;
    evicted[nevicted++] = a->gpu;
    a->gpu = NULL;
    resident_bytes -= a->bytes;
    resident_n--;
    st.evictions++;
    release_locked(a, ST_IDLE);
}

/* Evicts the least recently drawn assets until `bytes` more and one more
 * asset fit.  Evicts nothing unless that can succeed. */
static int make_room_locked(size_t bytes) {
    size_t budget = budget_bytes();
    if (used_bytes + bytes <= budget && committed_n < PS2_TEXHD_MAX_RESIDENT)
        return 1;
    if (bytes > budget) return 0;
    static victim v[PS2_TEXHD_MAX_RESIDENT];
    u32 n = 0;
    size_t can = 0;
    for (u32 i = 0; i < nassets && n < PS2_TEXHD_MAX_RESIDENT; i++) {
        if (assets[i].state != ST_RESIDENT) continue;
        u32 age = frame_no - assets[i].last_used;
        if (age < EVICT_AGE) continue;
        v[n].age = age;
        v[n].index = i;
        n++;
        can += assets[i].bytes;
    }
    if (used_bytes - can + bytes > budget
        || committed_n - n >= PS2_TEXHD_MAX_RESIDENT)
        return 0;
    qsort(v, n, sizeof *v, victim_cmp);
    for (u32 k = 0; k < n; k++) {
        if (used_bytes + bytes <= budget && committed_n < PS2_TEXHD_MAX_RESIDENT)
            break;
        evict_locked(v[k].index);
    }
    return used_bytes + bytes <= budget && committed_n < PS2_TEXHD_MAX_RESIDENT;
}

/* ---- interface --------------------------------------------------------- */

u32 ps2_texhd_ref(u64 file, const char *path, u32 tag, u32 png_w, u32 png_h,
                  u32 full_w, u32 full_h, u32 x, u32 y, u32 w, u32 h,
                  u32 flags, u32 variant) {
    u32 ref = 0;
    if (!w || !h || !full_w || !full_h || !png_w || !png_h
        || x + w > full_w || y + h > full_h)
        return 0;
    pthread_mutex_lock(&lock);
    if (!assets) {
        assets = (asset *)calloc(PS2_TEXHD_MAX_ASSETS, sizeof *assets);
        evicted = (void **)calloc(EVICTED_CAP, sizeof *evicted);
        for (u32 i = 0; i < HASH_N; i++) heads[i] = -1;
    }
    if (!assets || !evicted) goto out;
    u32 key = ((u32)(file ^ (file >> 32)) * 2654435761u) ^ (x * 73856093u)
              ^ (y * 19349663u)
              ^ (w * 83492791u) ^ h ^ (full_w << 7) ^ (full_h << 17)
              ^ (variant * 2246822519u);
    key = (key ^ (key >> 13)) & (HASH_N - 1u);
    for (s32 i = heads[key]; i >= 0; i = assets[i].next_hash) {
        const asset *a = &assets[i];
        if (a->file == file && a->full_w == full_w && a->full_h == full_h
            && a->x == x && a->y == y && a->w == w && a->h == h
            && a->flags == flags && a->variant == variant) {
            ref = ref_of((u32)i);
            goto out;
        }
    }
    {
        u32 slot;
        char *copy = SDL_strdup(path);
        if (!copy) goto out;
        if (free_head >= 0) {
            slot = (u32)free_head;
            free_head = assets[slot].next_job;
        } else if (nassets < PS2_TEXHD_MAX_ASSETS) {
            slot = nassets++;
        } else {
            SDL_free(copy);
            goto out;
        }
        asset *a = &assets[slot];
        u32 cx, cy, cw, ch, halvings;
        u16 gen = a->gen;
        memset(a, 0, sizeof *a);
        a->gen = gen;
        a->file = file;
        a->path = copy;
        a->tag = tag;
        a->bucket = key;
        a->png_w = png_w; a->png_h = png_h;
        a->full_w = full_w; a->full_h = full_h;
        a->x = x; a->y = y; a->w = w; a->h = h;
        a->max_scale = max_scale();
        a->flags = flags;
        a->variant = variant;
        plan(a, &cx, &cy, &cw, &ch, &halvings, &a->out_w, &a->out_h);
        a->bytes = chain_bytes(a->out_w, a->out_h, &a->levels);
        a->state = ST_IDLE;
        a->next_hash = heads[key];
        heads[key] = (s32)slot;
        live_n++;
        ref = ref_of(slot);
    }
out:
    pthread_mutex_unlock(&lock);
    return ref;
}

static void set_original_locked(asset *a, const u8 *rgba, u32 w, u32 h);

void ps2_texhd_set_original(u32 ref, const u8 *rgba, u32 w, u32 h) {
    if (!ref || !rgba) return;
    pthread_mutex_lock(&lock);
    asset *a = asset_of(ref);
    if (a) {
        set_original_locked(a, rgba, w, h);
        asset *b = a->alt ? asset_of(a->alt) : NULL;
        if (b && b != a) set_original_locked(b, rgba, w, h);
    }
    pthread_mutex_unlock(&lock);
}

static void set_original_locked(asset *a, const u8 *rgba, u32 w, u32 h) {
    {
        if (!a->alpha_seen && a->w == w && a->h == h) {
            size_t n = (size_t)w * h;
            u64 sum = 0;
            int mask = 1, uniform = 1;
            for (size_t i = 0; i < n; i++) {
                u8 v = rgba[i * 4u + 3u];
                sum += v;
                if (v != 128 && v != 255) mask = 0;
                if (v != rgba[3]) uniform = 0;
            }
            a->alpha_mask = (u8)mask;
            int keep = mask || (a->flags & PS2_TEXHD_GAME_ALPHA);
            a->alpha_mean = (u8)(sum / n);
            if (keep && uniform) {
                a->alpha_mode = ALPHA_UNIFORM;
                a->alpha_value = rgba[3];
            } else if (keep) {
                a->alpha = (u8 *)malloc(n);
                if (a->alpha) {
                    for (size_t i = 0; i < n; i++) a->alpha[i] = rgba[i * 4u + 3u];
                    a->alpha_mode = ALPHA_PLANE;
                }
            }
            if (a->alpha_mode != ALPHA_FILE) st.alpha_kept++;
            a->alpha_seen = 1;
        }
        if ((a->flags & PS2_TEXHD_GAME_SHADE) && !a->game_rgb && a->w == w && a->h == h) {
            a->game_rgb = (u8 *)malloc((size_t)w * h * 3u);
            if (a->game_rgb)
                for (size_t i = 0; i < (size_t)w * h; i++)
                    memcpy(a->game_rgb + i * 3u, rgba + i * 4u, 3);
        }
        if (a->panel_set && !a->panel_ok && a->w == w && a->h == h
            && a->panel_x >= a->x && a->panel_y >= a->y
            && a->panel_x + a->panel_w <= a->x + w && a->panel_y + a->panel_h <= a->y + h) {
            u32 sum[4] = { 0, 0, 0, 0 }, n = (u32)a->panel_w * a->panel_h;
            for (u32 y = 0; y < a->panel_h; y++)
                for (u32 x = 0; x < a->panel_w; x++) {
                    const u8 *p = rgba + ((size_t)(a->panel_y - a->y + y) * w
                                          + (a->panel_x - a->x + x)) * 4u;
                    for (int c = 0; c < 4; c++) sum[c] += p[c];
                }
            for (int c = 0; c < 4; c++) a->panel_rgba[c] = (u8)((sum[c] + n / 2u) / n);
            a->panel_ok = 1;
            ps2_log("texhd: panel %u,%u %ux%u in '%s' drawn flat in the game's own colour "
                    "%u,%u,%u alpha %u, %u texels round it too", a->panel_x, a->panel_y,
                    a->panel_w, a->panel_h, a->path, a->panel_rgba[0], a->panel_rgba[1],
                    a->panel_rgba[2], a->panel_rgba[3], a->panel_margin);
        }
    }
}

void ps2_texhd_set_alt(u32 ref, u32 alt) {
    if (!ref || ref == alt) return;
    pthread_mutex_lock(&lock);
    asset *a = asset_of(ref);
    if (a) a->alt = alt;
    pthread_mutex_unlock(&lock);
}

u32 ps2_texhd_alt(u32 ref) {
    if (!ref) return 0;
    pthread_mutex_lock(&lock);
    const asset *a = asset_of(ref);
    u32 alt = a ? a->alt : 0u;
    pthread_mutex_unlock(&lock);
    return alt;
}

void ps2_texhd_set_panel(u32 ref, u32 x, u32 y, u32 w, u32 h, u32 margin) {
    if (!ref || !w || !h) return;
    pthread_mutex_lock(&lock);
    asset *a = asset_of(ref);
    if (a && (a->flags & PS2_TEXHD_PANEL_FILL) && !a->panel_set) {
        a->panel_x = (u16)x; a->panel_y = (u16)y;
        a->panel_w = (u16)w; a->panel_h = (u16)h;
        a->panel_margin = (u16)margin;
        a->panel_set = 1;
    }
    pthread_mutex_unlock(&lock);
}

/* Ground tiles are the assets that always take the game's alpha. */
static void sample_use_locked(void) {
    size_t drawn = 0, ground = 0, held = 0;
    u32 nground = 0, nheld = 0;
    for (u32 i = 0; i < nassets; i++) {
        const asset *a = &assets[i];
        if (a->state != ST_RESIDENT) continue;
        int is_ground = (a->flags & PS2_TEXHD_GAME_ALPHA) != 0;
        if (is_ground) { held += a->bytes; nheld++; }
        if (frame_no - a->last_used > 1u) continue;
        drawn += a->bytes;
        if (is_ground) { ground += a->bytes; nground++; }
    }
    if ((double)drawn / 1048576.0 > st.drawn_mb_peak)
        st.drawn_mb_peak = (double)drawn / 1048576.0;
    if ((double)ground / 1048576.0 > st.ground_drawn_mb_peak)
        st.ground_drawn_mb_peak = (double)ground / 1048576.0;
    if (nground > st.ground_drawn_peak) st.ground_drawn_peak = nground;
    st.ground_resident_mb = (double)held / 1048576.0;
    st.ground_resident = nheld;
}

void ps2_texhd_new_frame(void) {
    pthread_mutex_lock(&lock);
    if (!(frame_no % 30u)) sample_use_locked();
    frame_no++;
    /* The budget was lowered in the menu, or graphics memory is short. */
    if (resident_bytes > budget_bytes() && !(frame_no % 30u)) {
        for (u32 i = 0; i < nassets && used_bytes > budget_bytes(); i++)
            if (assets[i].state == ST_RESIDENT
                && frame_no - assets[i].last_used >= 4u)
                evict_locked(i);
    }
    pthread_mutex_unlock(&lock);
}

void *ps2_texhd_use(u32 ref) {
    void *gpu = NULL;
    pthread_mutex_lock(&lock);
    asset *a = asset_of(ref);
    if (a) {
        u32 i = (ref & 0xFFFFu) - 1u;
        a->last_used = frame_no;
        if (a->state == ST_RESIDENT) {
            gpu = a->gpu;
        } else if (a->state == ST_IDLE && frame_no >= a->retry_at) {
            if (!make_room_locked(a->bytes)) {
                if (!a->refused) { a->refused = 1; st.over_budget++; }
                a->retry_at = frame_no + RETRY_FRAMES;
            } else {
                used_bytes += a->bytes;
                if (used_bytes > peak_bytes) peak_bytes = used_bytes;
                committed_n++;
                a->state = ST_QUEUED;
                if (!worker_state && !sync_mode()) {
                    pthread_t th;
                    worker_state = pthread_create(&th, NULL, worker_main, NULL) ? -1 : 1;
                    if (worker_state > 0) pthread_detach(th);
                }
                if (sync_mode() || worker_state < 0) {
                    decode_one_locked(i);
                } else {
                    push(&todo_head, &todo_tail, i);
                    pthread_cond_signal(&work_cv);
                }
            }
        }
    }
    pthread_mutex_unlock(&lock);
    return gpu;
}

void *ps2_texhd_gpu(u32 ref) {
    pthread_mutex_lock(&lock);
    const asset *a = asset_of(ref);
    void *gpu = a && a->state == ST_RESIDENT ? a->gpu : NULL;
    pthread_mutex_unlock(&lock);
    return gpu;
}

int ps2_texhd_next_upload(ps2_texhd_upload *out, size_t max_bytes) {
    int got = 0;
    pthread_mutex_lock(&lock);
    if (done_head >= 0 && (!max_bytes || sync_mode()
                           || assets[done_head].bytes <= max_bytes)) {
        u32 i = (u32)pop(&done_head, &done_tail);
        asset *a = &assets[i];
        a->state = ST_UPLOADING;
        out->ref = ref_of(i);
        out->w = a->out_w;
        out->h = a->out_h;
        out->levels = a->levels;
        out->flags = a->flags;
        out->pixels = a->pixels;
        out->bytes = a->bytes;
        a->pixels = NULL;
        got = 1;
    }
    pthread_mutex_unlock(&lock);
    return got;
}

void ps2_texhd_upload_done(ps2_texhd_upload *u, void *gpu) {
    pthread_mutex_lock(&lock);
    u32 i = (u->ref & 0xFFFFu) - 1u;
    asset *a = &assets[i];
    free(u->pixels);
    u->pixels = NULL;
    pending_bytes -= a->bytes;
    if (a->dead) {                    /* retired meanwhile */
        if (gpu && nevicted < EVICTED_CAP) evicted[nevicted++] = gpu;
        free_slot_locked(i);
    } else if (gpu) {
        a->gpu = gpu;
        a->state = ST_RESIDENT;
        resident_bytes += a->bytes;
        resident_n++;
        st.loads++;
    } else if (++a->gpu_fails < 3u) {
        /* Most likely graphics memory ran out: hold the store to 90% of what
         * it has now, which drops textures not drawn lately, and try this one
         * again in 5 seconds. The memory watch lifts the limit when memory
         * frees up. */
        u32 cap = (u32)((resident_bytes / 10u * 9u) >> 20);
        if (cap < 128u) cap = 128u;
        u32 p = ps2_texhd_pressure_mb();
        if (!p || cap < p) ps2_texhd_set_pressure_mb(cap);
        ps2_log("texhd: a GPU allocation failed (%u MB held); holding HD textures "
                "to %u MB and trying again", (u32)(resident_bytes >> 20), cap);
        release_locked(a, ST_IDLE);
        a->retry_at = frame_no + 300u;
    } else {
        st.failed++;
        release_locked(a, ST_FAILED);
    }
    pthread_cond_signal(&work_cv);
    pthread_mutex_unlock(&lock);
}

void *ps2_texhd_next_evicted(void) {
    pthread_mutex_lock(&lock);
    void *g = nevicted ? evicted[--nevicted] : NULL;
    pthread_mutex_unlock(&lock);
    return g;
}

void ps2_texhd_get_status(ps2_texhd_status *out) {
    pthread_mutex_lock(&lock);
    *out = st;
    out->assets = live_n;
    out->resident = resident_n;
    out->queued = committed_n - resident_n;
    out->resident_mb = (double)resident_bytes / 1048576.0;
    out->reserved_mb = (double)used_bytes / 1048576.0;
    out->peak_mb = (double)peak_bytes / 1048576.0;
    out->budget_mb = (double)budget_bytes() / 1048576.0;
    pthread_mutex_unlock(&lock);
}

void ps2_texhd_report(void) {
    ps2_texhd_status s;
    ps2_texhd_get_status(&s);
    if (!s.assets) return;
    ps2_log("texhd: the game's own alpha kept for %u of them (a 128/255 mask or "
            "opaque); %u others have alpha unlike the original's",
            s.alpha_kept, s.alpha_differs);
    if (s.ground_resident || s.ground_drawn_peak)
        ps2_log("texhd: drawn in one frame at most %.0f MB, of it ground %.0f MB "
                "(%u tiles); ground held now %.0f MB (%u tiles)", s.drawn_mb_peak,
                s.ground_drawn_mb_peak, s.ground_drawn_peak, s.ground_resident_mb,
                s.ground_resident);
    else
        ps2_log("texhd: drawn in one frame at most %.0f MB", s.drawn_mb_peak);
    ps2_log("texhd: %u assets, %u loads, %u resident (%.0f MB, peak %.0f of %.0f MB), "
            "%u waiting, %u evictions, %u never fitted, %u failed; decode %.0f ms "
            "in all, %.0f ms longest",
            s.assets, s.loads, s.resident, s.resident_mb, s.peak_mb, s.budget_mb,
            s.queued, s.evictions, s.over_budget, s.failed, s.decode_ms,
            s.decode_ms_max);
}

static u32 retire_where(int (*keep)(u64 file, void *ctx), void *ctx,
                        u32 flag_mask, u32 flag_value, double *mb_out) {
    u32 n = 0;
    size_t gone = 0;
    pthread_mutex_lock(&lock);
    for (u32 i = 0; i < nassets; i++) {
        asset *a = &assets[i];
        if (a->state == ST_FREE || a->dead || (keep && keep(a->file, ctx))
            || (a->flags & flag_mask) != flag_value)
            continue;
        switch (a->state) {
        case ST_QUEUED:
            st.retired_queued++;
            unlink_job_locked(&todo_head, &todo_tail, i);
            release_locked(a, ST_IDLE);
            break;
        case ST_DECODED:
            st.retired_queued++;
            unlink_job_locked(&done_head, &done_tail, i);
            free(a->pixels);
            a->pixels = NULL;
            pending_bytes -= a->bytes;
            release_locked(a, ST_IDLE);
            break;
        case ST_DECODING:
        case ST_UPLOADING:
            /* The worker or the renderer holds it: freed when it is done. */
            used_bytes -= a->bytes;
            committed_n--;
            a->dead = 1;
            st.retired_busy++;
            n++;
            continue;
        case ST_RESIDENT:
            if (nevicted >= EVICTED_CAP) continue;       /* next time */
            evicted[nevicted++] = a->gpu;
            a->gpu = NULL;
            resident_bytes -= a->bytes;
            gone += a->bytes;
            resident_n--;
            release_locked(a, ST_IDLE);
            break;
        default:
            break;
        }
        n++;
        free_slot_locked(i);
    }
    st.retired += n;
    pthread_cond_signal(&work_cv);
    pthread_mutex_unlock(&lock);
    if (mb_out) *mb_out = (double)gone / 1048576.0;
    return n;
}

u32 ps2_texhd_retire(int (*keep)(u64 file, void *ctx), void *ctx,
                     double *mb_out) {
    return retire_where(keep, ctx, 0u, 0u, mb_out);
}

u32 ps2_texhd_retire_flags(u32 mask, u32 value, double *mb_out) {
    return retire_where(NULL, NULL, mask, value, mb_out);
}

void ps2_texhd_tag_stats(u32 tag, ps2_texhd_tag_status *out) {
    memset(out, 0, sizeof *out);
    pthread_mutex_lock(&lock);
    for (u32 i = 0; i < ntags; i++)
        if (tags[i].tag == tag) *out = tags[i].s;
    pthread_mutex_unlock(&lock);
}
