/* Where a pixel of one GS storage format lies: page and block sizes, and the
 * block order inside a page.  Filled by gs_psm_geom() in ps2_gs.c. */
#ifndef PS2_GS_GEOM_H
#define PS2_GS_GEOM_H

#include "ps2_runtime.h"

typedef struct {
    u32 pw, ph;
    u32 bw, bh;
    u32 bits;
    const u8 *tab;
    u32 tabcols;
    u32 pwsh, phsh, bwsh, bhsh;
    u32 pwmask, phmask, bwmask, bhmask;
    const u16 *off;
} gs_geom;

#endif
