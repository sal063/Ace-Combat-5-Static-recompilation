/* "Skip repeated texture conversion" (PS2_TEX_SKIP; off by default).
 * The decoder in ps2_gs.c calls these in the order
 * below, on the decoding thread only.
 *
 * "1" leaves out the pixel loop when the input hash equals the one this
 * identity (TEX0, TEXCLUT, level) was last decoded from and the store still
 * holds that result.  "check" decodes anyway and compares every such case with
 * the stored pixels, byte for byte.  Check mode also runs a negative control, a
 * deliberately wrong test that ignores the texel blocks: it must report
 * mismatches, or the comparison proves nothing. */
#ifndef PS2_GS_TEXSKIP_H
#define PS2_GS_TEXSKIP_H

#include <stddef.h>
#include "ps2_gs_geom.h"

enum { PS2_TEXSKIP_OFF, PS2_TEXSKIP_ON, PS2_TEXSKIP_CHECK };

/* Everything the pixel loop reads.  A change to the decoder that reads more
 * must add it here. */
typedef struct {
    u32 psm, tbp, tbw, tw, th;
    const gs_geom *g;               /* of psm */
    const u32 *pal;                 /* 256 expanded entries; NULL if not indexed */
    u64 texa;                       /* TEXA, used by the formats without one */
    const u8 *vram;
    size_t vram_size;
    const u8 *const *page_base;     /* per-page redirect, or NULL */
    u32 pages;                      /* entries in page_base */
} ps2_texskip_input;

/* One decode in flight.  Zeroed means the skip is off for it. */
typedef struct {
    int mode;
    int ok;                         /* the input could be hashed */
    int would, would_wrong, skipped;
    void *entry;
    u64 t0, clut;
    u32 lod, w, h;
    u64 in, pal, out;
    u64 began;
} ps2_texskip_decode;

/* The mode in force.  The option may change while playing. */
int  ps2_texskip_mode(void);
/* Hash the input.  True when the pixel loop could be left out; the caller then
 * says with ps2_texskip_take() whether it will be. */
int  ps2_texskip_lookup(ps2_texskip_decode *d, const ps2_texskip_input *in,
                        u64 t0, u64 clut, u32 lod);
/* needs_pixels: a same-size replacement is written into the decoded pixels. */
void ps2_texskip_take(ps2_texskip_decode *d, int needs_pixels);
void ps2_texskip_loop_begin(ps2_texskip_decode *d);
void ps2_texskip_loop_end(ps2_texskip_decode *d);
/* Check mode: compare the decoded pixels with what a skip would have kept. */
void ps2_texskip_compare(ps2_texskip_decode *d, const u8 *pixels, u32 bytes,
                         u64 key, u32 hash, int same_size_rep);
/* The store entry a skipped decode keeps. */
void ps2_texskip_held(const ps2_texskip_decode *d, u32 *index, u32 *hash);
/* Remember the result of a decode that ran. */
void ps2_texskip_store(ps2_texskip_decode *d, u32 index, u64 key, u32 hash,
                       int same_size_rep);

void ps2_texskip_reset(void);
void ps2_texskip_report(void);

#endif
