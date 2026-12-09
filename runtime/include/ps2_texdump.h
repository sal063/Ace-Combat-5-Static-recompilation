#ifndef PS2_TEXDUMP_H
#define PS2_TEXDUMP_H
/* Save the game's decoded textures as PNG files, to see what could be
 * replaced.  Off by default.  The files hold the game's artwork: don't share
 * them. */
#include "ps2_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int enabled;
    u32 saved;            /* files written this session */
    u32 skipped_busy;     /* textures that kept changing (movies, animation) */
    u64 bytes;            /* written this session */
    int full;             /* a session limit was reached */
} ps2_texdump_status;

/* PS2_TEXTURE_DUMP=1 turns it on at start; PS2_TEXTURE_DUMP_DIR moves the
 * folder (default texture_dumps in the working folder). */
void ps2_texdump_set_enabled(int on);
void ps2_texdump_get_status(ps2_texdump_status *out);

/* Offer a texture.  Cheap when off or already seen.  `key` identifies the
 * guest texture slot, `version` its current contents. */
void ps2_texdump_offer(u64 key, u32 version, const u8 *rgba, u32 w, u32 h);

#ifdef __cplusplus
}
#endif
#endif
