#ifndef PS2_UPMIX_H
#define PS2_UPMIX_H

#include "ps2_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Stereo to 5.1 upmix of the game's 48 kHz mix (ps2_upmix.c).  Output frames
 * are six floats in SDL's 5.1 order: front left, front right, centre, LFE,
 * rear left, rear right.  The output runs PS2_UPMIX_LATENCY frames behind the
 * input; the first that many frames are silence. */
#define PS2_UPMIX_LATENCY 1024u
#define PS2_UPMIX_CHANNELS 6

typedef struct ps2_upmix ps2_upmix;

ps2_upmix *ps2_upmix_create(void);       /* NULL when out of memory */
void ps2_upmix_destroy(ps2_upmix *u);
void ps2_upmix_reset(ps2_upmix *u);       /* forget all sound, keep the tables */
/* frames stereo s16 frames in, frames six-channel float frames out. */
void ps2_upmix_run(ps2_upmix *u, const s16 *in, float *out, u32 frames);
/* Returns the number of failed checks (0 when all pass). */
int ps2_upmix_selftest(void);

#ifdef __cplusplus
}
#endif

#endif
