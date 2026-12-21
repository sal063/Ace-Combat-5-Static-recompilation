#ifndef PS2_TEXHD_H
#define PS2_TEXHD_H
/* Larger-than-original replacement textures: what to load, decoding on a
 * worker thread, and the memory budget.  The renderer (ps2_video.c) owns the
 * GPU images.
 *
 * An "asset" is one window of one replacement file.  The decoded-texture store
 * keeps the game's own pixels and only records an asset reference beside them,
 * so a draw uses the original until the asset is on the GPU, and again if it
 * is evicted or never fits.
 *
 * Threads: ps2_texhd_ref runs on the GS thread; everything else except the
 * worker runs on the render thread. */
#include "ps2_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_TEXHD_MAX_ASSETS    49152u
#define PS2_TEXHD_MAX_RESIDENT  1536u    /* GPU allocations and descriptor sets */
#define PS2_TEXHD_MAX_LEVELS    13u

/* The graphics card's memory (its largest device-local heap), set by the
 * renderer at start-up; 0 until then. shared: integrated graphics, whose
 * memory is the computer's own. */
extern u32 ps2_texhd_vram_mb;
extern int ps2_texhd_vram_shared;
/* What Windows (the driver) allows this program on that memory at start-up,
 * through VK_EXT_memory_budget; 0 if the driver does not say. */
extern u32 ps2_texhd_os_budget_mb;
/* What texture_budget_mb = -1 (automatic) stands for, in MB. */
int ps2_texhd_auto_budget_mb(void);
/* A lower limit while graphics memory is short, in MB (0: none). Set by the
 * renderer's memory watch and after a failed GPU allocation; the store then
 * drops textures not drawn lately until it fits. */
void ps2_texhd_set_pressure_mb(u32 mb);
u32 ps2_texhd_pressure_mb(void);

#define PS2_TEXHD_CLAMP      1u   /* sample with the edges clamped */
#define PS2_TEXHD_GAME_ALPHA 2u   /* always the game's alpha, never the file's */
#define PS2_TEXHD_FULL_ALPHA 4u   /* alpha 0..255 (else PS2's, 128 opaque) ... */
#define PS2_TEXHD_ALPHA_FIXED 8u  /* ...as stated; else found from the pixels,
                                     with FULL_ALPHA where they do not tell */
#define PS2_TEXHD_PANEL_FILL 16u  /* one box drawn flat: ps2_texhd_set_panel */
#define PS2_TEXHD_GAME_SHADE 32u  /* the file's fine detail on the game's own
                                     light and colour (ground tiles) */

/* Which alpha convention RGBA pixels look like: 1 full 0..255, 0 PS2's
 * (128 opaque), `fallback` where they do not tell.  More texels in 129..254
 * than in 120..128 means full; any in 120..254 otherwise means PS2's; only
 * 0..119 and 255 do not tell.  Counts go to *hi_out and *mid_out if given. */
int ps2_texhd_alpha_full(const u8 *rgba, size_t texels, int fallback,
                         u32 *hi_out, u32 *mid_out);

/* A reference (never 0) to the window x,y,w,h, in original texels, of a
 * png_w x png_h file (PNG or JPEG) standing for a full_w x full_h texture.
 * `file` identifies the file (a hash of its path and state); `path` is copied.
 * `tag` names the pack, for its alpha counts (ps2_texhd_tag_stats).
 * `variant` separates uses that need different game alpha.  0 if refused.
 * A reference stays valid until its asset is retired (ps2_texhd_retire);
 * after that it is simply never on the GPU, and the original is drawn. */
u32 ps2_texhd_ref(u64 file, const char *path, u32 tag, u32 png_w, u32 png_h,
                  u32 full_w, u32 full_h, u32 x, u32 y, u32 w, u32 h,
                  u32 flags, u32 variant);

/* Retires every asset whose `file` key `keep` refuses (all if keep is NULL):
 * a GPU image goes the way of an eviction (the renderer frees it once no frame
 * in flight uses it), one being decoded or uploaded is dropped when that
 * finishes.  Returns how many were retired; *mb_out, if given, the resident
 * MB among them. */
u32 ps2_texhd_retire(int (*keep)(u64 file, void *ctx), void *ctx,
                     double *mb_out);
/* The same for every asset whose flags, masked, equal `value`: those a changed
 * setting will not ask for again, so they do not hold GPU slots meanwhile. */
u32 ps2_texhd_retire_flags(u32 mask, u32 value, double *mb_out);

/* Per pack (tag): files whose alpha looked far from the original's, files
 * whose alpha suggests the other convention. */
typedef struct { u32 alpha_differs, alpha_suspect, decoded; } ps2_texhd_tag_status;
void ps2_texhd_tag_stats(u32 tag, ps2_texhd_tag_status *out);

/* The game's own pixels for `ref` (the w x h window, alpha already doubled),
 * given before the first use.  If their alpha is only ever 128 or 255 it is a
 * mask (the water mask of terrain, or plain opaque) that later draws test, so
 * the replacement keeps that alpha, scaled up, in place of the file's.  With
 * PS2_TEXHD_GAME_SHADE their colours are kept too: the loaded file is evened
 * out to the game's light, shadow, and colour at the game's resolution (both
 * softened over 3x3 texels), keeping only the file's finer detail. */
void ps2_texhd_set_original(u32 ref, const u8 *rgba, u32 w, u32 h);

/* For a reference made with PS2_TEXHD_PANEL_FILL: the box x,y,w,h, in original
 * texels, that the game stretches over a large area in thin strips.  When it
 * loads, the box and `margin` texels round it are filled with one colour, the
 * average of the game's own texels in the box (from ps2_texhd_set_original),
 * so filtering at the strips' edges never reads the transparent texels a pack
 * leaves round it.  Without the game's texels the file is used as it is. */
void ps2_texhd_set_panel(u32 ref, u32 x, u32 y, u32 w, u32 h, u32 margin);

/* A second version of `ref`'s file for some draws to use instead (the panel
 * box drawn flat, for wide draws only): `alt` is given the game's pixels with
 * `ref` and loaded whenever `ref` is used.  ps2_texhd_alt gives it, or 0. */
void ps2_texhd_set_alt(u32 ref, u32 alt);
u32 ps2_texhd_alt(u32 ref);

/* Once per rendered frame. */
void ps2_texhd_new_frame(void);
/* A draw uses `ref` this frame.  Returns the renderer's object if it is on the
 * GPU; otherwise NULL, and the asset is queued if the budget allows. */
void *ps2_texhd_use(u32 ref);
/* The object again, without counting a use. */
void *ps2_texhd_gpu(u32 ref);

typedef struct {
    u32 ref, w, h, levels, flags;
    u8 *pixels;            /* all levels, tightly packed; give back with done */
    size_t bytes;
} ps2_texhd_upload;

/* A decoded asset waiting to be uploaded, at most `max_bytes` large unless
 * max_bytes is 0.  Returns 0 if there is none. */
int ps2_texhd_next_upload(ps2_texhd_upload *out, size_t max_bytes);
/* `gpu` is the renderer's object, or NULL if it could not be made. */
void ps2_texhd_upload_done(ps2_texhd_upload *u, void *gpu);
/* Objects the budget has dropped; the renderer must free them. */
void *ps2_texhd_next_evicted(void);

typedef struct {
    u32 assets, resident, queued;
    u32 loads, evictions, failed;
    u32 retired;           /* dropped because their pack changed */
    u32 retired_busy;      /* ...of them while being decoded or uploaded */
    u32 retired_queued;    /* ...or while queued or waiting for upload */
    u32 over_budget;       /* different assets refused for lack of room */
    u32 alpha_kept;        /* assets using the game's own alpha */
    u32 alpha_differs;     /* others whose alpha is far from the original's */
    double resident_mb, reserved_mb, peak_mb, budget_mb;
    double decode_ms, decode_ms_max;
    /* Sampled every 30 frames: what the frame before drew, and the ground
     * tiles' share of it; the most seen of each. */
    double drawn_mb_peak, ground_drawn_mb_peak, ground_resident_mb;
    u32 ground_resident, ground_drawn_peak;
} ps2_texhd_status;

void ps2_texhd_get_status(ps2_texhd_status *out);
void ps2_texhd_report(void);

#ifdef __cplusplus
}
#endif
#endif
