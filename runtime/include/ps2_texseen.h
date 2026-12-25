#ifndef PS2_TEXSEEN_H
#define PS2_TEXSEEN_H
/* The seen-texture index: every replacement name the game asked for, kept
 * across sessions in <replacements>/_index/<game id>_seen.csv, for checking
 * which files of a pack the game can ever use.  Off unless
 * [graphics] record_seen_textures = 1 or PS2_TEXREP_RECORD=1.
 *
 * The file (UTF-8, one header line, no duplicate names):
 *     name,kind,orig_w,orig_h,psm,count,first_field
 * name   the file name stem a pack would use, without extension
 * kind   pcsx2 | region | terrain | override
 * orig_w, orig_h  the size the file stands for (a region's size for region)
 * psm    the PS2 pixel format, decimal
 * count  how often it was looked up, summed over sessions
 * first_field  the field of the session that first saw it, earliest kept */
#include "ps2_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { PS2_SEEN_PCSX2, PS2_SEEN_REGION, PS2_SEEN_TERRAIN, PS2_SEEN_OVERRIDE };

/* The replacements folder; before any other call. */
void ps2_texseen_set_dir(const char *dir);
/* Recording now?  The first time this is true the existing file is read. */
int  ps2_texseen_on(void);
/* Notes one lookup of `name`; returns its row (for ps2_texseen_bump), or -1.
 * A later "override" replaces "pcsx2" or "region"; nothing else changes kind. */
int  ps2_texseen_note(const char *name, int kind, u32 w, u32 h, u32 psm);
void ps2_texseen_bump(int row);
/* Once a field: the field number; writes the file now and then. */
void ps2_texseen_poll(unsigned long long field);
/* Writes the file if anything changed. */
void ps2_texseen_flush(void);
/* Rows held, and rows new this session. */
void ps2_texseen_counts(u32 *rows, u32 *fresh);

#ifdef __cplusplus
}
#endif
#endif
