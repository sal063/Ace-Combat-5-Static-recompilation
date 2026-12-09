#ifndef PS2_TEXREP_H
#define PS2_TEXREP_H
/* Texture replacement with packs that use PCSX2's file names.  Only replacements the same size as the original texture
 * are supported so far. */
#include "ps2_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    u32 files;            /* replacement files found */
    u32 skipped_region;   /* names with a region, not supported yet */
    u32 duplicates;       /* same name in two folders; the first one wins */
    u32 matched;          /* different files whose texture the game has used */
    u32 wrong_size;       /* ...of which not the original size, not applied */
    u32 unreadable;
} ps2_texrep_status;

/* PCSX2's name for a texture.  `clut_hash` is used when `has_clut`. */
typedef struct {
    u64 tex_hash, clut_hash;
    int has_clut;
    u32 bits;
} ps2_texrep_name;

u64 ps2_texrep_hash(const void *data, size_t n);

/* Nonzero if names are worth computing: replacements are on and files were
 * found, or PS2_TEXNAMES is logging them. */
int ps2_texrep_wanted(void);
/* The same, for one format and size (a name's `bits`): no file can match
 * otherwise, so there is no need to hash the texture. */
int ps2_texrep_wants(u32 bits);
void ps2_texrep_get_status(ps2_texrep_status *out);

/* If a replacement exists for `name`, write it over `rgba` (tw x th, the
 * decoded picture; the file is full_w x full_h) and return 1. */
int ps2_texrep_apply(const ps2_texrep_name *name, u32 full_w, u32 full_h,
                     u8 *rgba, u32 tw, u32 th);

#ifdef __cplusplus
}
#endif
#endif
