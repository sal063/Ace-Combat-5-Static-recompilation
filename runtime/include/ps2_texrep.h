#ifndef PS2_TEXREP_H
#define PS2_TEXREP_H
/* Texture replacement with packs that use PCSX2's file names.  A file
 * the same size as the original is written over the decoded texture; a larger one is loaded beside
 * it by ps2_texhd.c. */
#include "ps2_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    u32 files;            /* replacement files found */
    u32 region_files;     /* of those, names with a CLAMP region */
    u32 duplicates;       /* same name in two folders; one wins */
    u32 matched;          /* different files whose texture the game has used */
    u32 larger;           /* ...of which larger than the original */
    u32 wrong_size;       /* ...of which smaller than it, not applied */
    u32 unreadable;
    u32 terrain_files;    /* ground tiles named by their own bytes */
    u32 terrain_matched;  /* ...of which the game has drawn */
    u32 terrain_lookups;  /* 64x64 ground windows looked up (each new content) */
    u32 terrain_hits;     /* ...of which found */
} ps2_texrep_status;

/* PCSX2's name for a texture.  `clut_hash` is used when `has_clut`. */
typedef struct {
    u64 tex_hash, clut_hash;
    int has_clut;
    u32 bits;
    u32 region_w, region_h;   /* the "-rWxH" part; both 0 for a whole texture */
} ps2_texrep_name;

u64 ps2_texrep_hash(const void *data, size_t n);

/* Nonzero if names are worth computing: replacements are on and files were
 * found, or PS2_TEXNAMES is logging them. */
int ps2_texrep_wanted(void);
/* The same, for one format and size (a name's `bits`): no file can match
 * otherwise, so there is no need to hash the texture.  Returns the kinds of
 * name some file has. */
#define PS2_TEXREP_WHOLE  1
#define PS2_TEXREP_REGION 2
int ps2_texrep_wants(u32 bits);
/* Whether any file could match a region name of this size (as in "-rWxH-").
 * Hashing a region costs real time on the GS thread, and the game clamps whole
 * 512x512 pages as well as 64x64 tiles, so ask before hashing. */
int ps2_texrep_wants_region(u32 bits, u32 region_w, u32 region_h);
void ps2_texrep_get_status(ps2_texrep_status *out);

/* The file replacing `name` (a full_w x full_h texture), or -1.  *seen gets
 * the name's row in the seen-texture index (ps2_texseen.h), or -1.  With
 * PS2_TEXNAMES it also writes each different name once. */
int ps2_texrep_lookup(const ps2_texrep_name *name, u32 full_w, u32 full_h,
                      int *seen);
int ps2_texrep_same_size(int id, u32 full_w, u32 full_h);
/* For a same-size file: writes it over `rgba` (tw x th, the decoded picture)
 * and returns a non-zero tag naming the file (path, size, time, alpha mode), or
 * 0 if nothing was written.  XOR the tag into the texture's content hash. */
u32 ps2_texrep_apply_same(int id, u32 full_w, u32 full_h,
                          u8 *rgba, u32 tw, u32 th);
/* A ps2_texhd reference to the window x,y,w,h (original texels), or 0.
 * `region` says the window is a CLAMP region, drawn with its edges clamped;
 * `palette` tells apart uses of one tile with different palettes. */
u32 ps2_texrep_ref(int id, u32 full_w, u32 full_h, u32 x, u32 y, u32 w, u32 h,
                   int region, u64 palette);

/* The second naming scheme, for 64x64 8-bit ground tiles: files under a folder
 * called "terrain", named by the 64-bit FNV-1a of the tile's 4096 palette
 * indices in 16 hex digits.  ps2_texrep_lookup_terrain returns a file id or
 * -1.  ps2_texrep_prefer says which of two ids (either may be -1) wins: the
 * folder higher in priority, the terrain one on a tie. */
int ps2_texrep_has_terrain(void);
int ps2_texrep_lookup_terrain(const u8 *indices4096, int *seen);
int ps2_texrep_prefer(int pcsx2_id, int terrain_id);

/* ---- packs ------------------------------------------------------------------
 * Each folder directly under the replacements folder is a pack, except those
 * whose names start with '_' or '.'.  priority.txt orders them (first
 * highest) and a line "-name" switches one off.  Changes are read again in the
 * background and take effect at the next field: ps2_texrep_poll, on the GS
 * thread, swaps in the new index and returns 1, after which every answer the
 * GS has kept (names, decoded textures) must be dropped. */
int ps2_texrep_poll(unsigned long long field);
/* At exit: per-pack summary, and the seen index written. */
void ps2_texrep_report(void);

#define PS2_TEXPACK_MAX 64
enum { PS2_TEXPACK_1X, PS2_TEXPACK_2X, PS2_TEXPACK_4X, PS2_TEXPACK_OTHER_INT,
       PS2_TEXPACK_NON_INT, PS2_TEXPACK_BUCKETS };

typedef struct {
    u32 hist[PS2_TEXPACK_BUCKETS];   /* by size against the original */
    u32 smaller;          /* smaller than the original: never used */
    u32 aspect;           /* width and height scaled differently */
    u32 shrunk;           /* larger than texture_max_scale allows: shrunk */
    u32 unreadable;
} ps2_texpack_quality;

typedef struct {
    char name[96];        /* the folder; "" for files directly in the folder */
    int enabled;
    int listed;           /* named in priority.txt */
    int movable;          /* a real folder (not the loose files) */
    u32 position;         /* in priority order, 0 first */
    char scheme[128];     /* naming schemes found, in words */
    u32 files;            /* all files */
    u32 png, jpg, other;  /* by format; other = not an image */
    u32 pcsx2, region, terrain, overrides, invalid;
    u64 bytes;
    u32 in_use;           /* files that win their name (when enabled) */
    u32 matched;          /* different files the game used this session */
    u32 matched_now;      /* ...of the files in use now */
    ps2_texpack_quality files_q;    /* every PCSX2-named file, from its header */
    ps2_texpack_quality matched_q;  /* the files used this session */
    u32 alpha_differs, alpha_suspect, decoded;   /* HD files decoded */
    u32 added, removed, changed;    /* at the last rescan */
    /* pack.toml, all optional */
    int has_meta, meta_problems;
    char title[96], author[96], version[32], source[160], licence[160];
    char notes[256];
    int full_alpha;       /* alpha = "full-255" */
    int priority_hint;    /* priority = n: higher first among unlisted packs */
} ps2_texpack_info;

/* The packs in priority order; returns how many (at most `max`). */
u32  ps2_texpack_list(ps2_texpack_info *out, u32 max);
/* Change priority.txt and read the packs again.  Return 0 if refused. */
int  ps2_texpack_set_enabled(const char *name, int on);
int  ps2_texpack_move(const char *name, int delta);
void ps2_texpack_rescan(void);
int  ps2_texpack_busy(void);          /* a rescan is under way or waiting */
const char *ps2_texpack_dir(void);
/* When the packs were last read: changes found, time, how long it took. */
void ps2_texpack_last_scan(char *text, size_t n);
/* [graphics] record_seen_textures; PS2_TEXREP_RECORD wins. */
int  ps2_texpack_record(void);
int  ps2_texpack_record_forced(void);
/* [graphics] texture_pack_autoscan; PS2_TEXPACK_AUTOSCAN wins. */
int  ps2_texpack_autoscan(void);
int  ps2_texpack_autoscan_forced(void);

#ifdef __cplusplus
}
#endif
#endif
