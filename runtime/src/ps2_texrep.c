/* Texture replacement.  See ps2_texrep.h.
 *
 * Files go anywhere under the replacements folder (default
 * texture_replacements; PS2_TEXREP_DIR moves it), named as PCSX2 names them:
 *     TEXhash[-CLUThash]-bits.png
 * Each folder directly under it is a pack; where two packs hold the same name,
 * see pack_rank().  Folders starting with '_' or '.' are not read.
 *
 * A second scheme covers ground tiles: <anything>/terrain/.../<16 HEX>.jpg
 * (or .png), the name being the 64-bit FNV-1a of the 64x64 tile's 4096 palette
 * indices as the game stores them.  No palette is part of that name.
 *
 * The folder is read at first use, and again (on a background thread) when
 * the packs change from the menu, on a rescan, or by the optional automatic
 * check.  The new index replaces the old one at the start of a field, on the
 * GS thread (ps2_texrep_poll).  PS2_TEXNAMES=<file> writes every different
 * name the game's textures produce, for comparing with a pack.
 *
 * This is written from a description of PCSX2's naming, not from its code. */
#include "ps2_texrep.h"
#include "ps2_settings.h"
#include "ps2_texhd.h"
#include "ps2_texseen.h"

#define XXH_INLINE_ALL
#include "xxhash.h"

#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

/* ---- the index ----------------------------------------------------------- */

enum { K_PCSX2, K_REGION, K_TERRAIN, K_INVALID, K_OTHER, K_META };
enum { E_PNG, E_JPG, E_OTHER };
/* A file's alpha convention: found from its pixels (the pack's value where
 * they do not tell), or fixed by pack.toml's [alpha_files]. */
enum { ALPHA_AUTO_PCSX2, ALPHA_AUTO_FULL, ALPHA_FIXED_PCSX2, ALPHA_FIXED_FULL };

typedef struct {
    char *path;              /* dir/rel, owned */
    const char *rel;         /* into path */
    u64 size, mtime;
    u32 w, h;                /* PCSX2 names: from the header; 0 unknown */
    int head;                /* 1 header read, -1 unreadable, 0 not tried */
    u16 pack;
    u8 kind, ext;
    u8 change;               /* against the last index: 0 same, 1 new, 2 changed */
    u8 alpha;                /* ALPHA_* */
    ps2_texrep_name nm;
    u64 tile;
} filerec;

typedef struct {
    ps2_texrep_name name;
    u64 tile;                /* terrain entries: the hash in the file name */
    const char *path;        /* the filerec's */
    u64 key;                 /* path, size, time, and alpha convention */
    u64 path_hash;
    u32 rank, order;         /* folder priority; lower wins */
    u16 pack;
    u8 alpha;                /* ALPHA_* */
    u8 *rgba;                /* same-size files: loaded on first use, alpha scaled */
    u32 w, h;                /* the file's size, read from its header on first use */
    int size_state;          /* 0 not read, 1 known, -1 unreadable */
    int state;               /* rgba: 0 not loaded, 1 loaded, -1 unreadable */
    int counted;
} entry;

#define ALPHA_FILES_MAX 256
typedef struct {
    ps2_texpack_info info;
    u32 tag;                 /* for ps2_texhd_tag_stats */
    u32 rank, order;
    char (*alpha_names)[72]; /* pack.toml [alpha_files], owned */
    u8 *alpha_modes;         /* 1 full-255 */
    u32 nalpha;
} pack;

typedef struct {
    filerec *files;
    u32 nfiles;
    pack packs[PS2_TEXPACK_MAX];
    u32 npacks;
    entry *entries, *tiles;
    u32 nentries, ntiles;
    u64 *region_sizes;       /* region names' bits and sizes, sorted */
    u32 nregion_sizes, region_files, duplicates;
    u8 bits_used[1u << 14];  /* by format and size */
    u64 *keys;               /* entries' and tiles' keys, sorted */
    u32 nkeys;
    u64 config;              /* packs, order, and switches, hashed */
    u32 added, removed, changed;
    u32 heads_read;          /* PNG headers opened for this read */
    int partial;             /* headers not read: size counts incomplete */
    double ms;
} texindex;

#define TERRAIN_ID 0x01000000
#define RANK_LISTED_MAX PS2_TEXPACK_MAX
#define RANK_BUTTONS RANK_LISTED_MAX
#define RANK_OTHER   (RANK_LISTED_MAX + 1u)

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int scanned;
static texindex *cur, *pending;
static int building, want_scan, scan_auto;
static char dir_name[1024] = "texture_replacements";
static ps2_texrep_status st;
static char last_scan[160];
static unsigned long long field_now;

/* Per pack name, for the whole session: survives every rescan. */
typedef struct {
    char name[96];
    u32 matched;
    ps2_texpack_quality q;
} pack_session;
static pack_session sess[PS2_TEXPACK_MAX * 2];
static u32 nsess;
/* Path hashes of the files used this session. */
#define USED_SLOTS (1u << 16)
static u64 *used_set;
static u32 nused;

static int names_state = -1;
static FILE *names_file;
/* PS2_TEXNAMES keeps three quarters of this many; one flight makes over 50000
 * different names, mostly changing screen images. */
#define NAME_SLOTS (1u << 20)
static u64 *names_seen;
static u32 nnames_seen;

u64 ps2_texrep_hash(const void *data, size_t n) {
    return (u64)XXH3_64bits(data, n);
}

static int name_cmp(const void *a, const void *b) {
    const ps2_texrep_name *x = (const ps2_texrep_name *)a;
    const ps2_texrep_name *y = (const ps2_texrep_name *)b;
    if (x->tex_hash != y->tex_hash) return x->tex_hash < y->tex_hash ? -1 : 1;
    if (x->clut_hash != y->clut_hash) return x->clut_hash < y->clut_hash ? -1 : 1;
    if (x->has_clut != y->has_clut) return x->has_clut - y->has_clut;
    if (x->bits != y->bits) return x->bits < y->bits ? -1 : 1;
    if (x->region_w != y->region_w) return x->region_w < y->region_w ? -1 : 1;
    if (x->region_h != y->region_h) return x->region_h < y->region_h ? -1 : 1;
    return 0;
}

static u64 region_key(u32 bits, u32 w, u32 h) {
    return (u64)(bits & 0x3FFFu) | ((u64)w << 16) | ((u64)h << 32);
}

static int u64_cmp(const void *a, const void *b) {
    u64 x = *(const u64 *)a, y = *(const u64 *)b;
    return x < y ? -1 : x > y;
}

static int entry_cmp(const void *a, const void *b) {
    const entry *x = (const entry *)a, *y = (const entry *)b;
    int c = name_cmp(&x->name, &y->name);
    if (c) return c;
    if (x->rank != y->rank) return x->rank < y->rank ? -1 : 1;
    if (x->order != y->order) return x->order < y->order ? -1 : 1;
    return strcmp(x->path, y->path);
}

static int tile_cmp(const void *a, const void *b) {
    const entry *x = (const entry *)a, *y = (const entry *)b;
    if (x->tile != y->tile) return x->tile < y->tile ? -1 : 1;
    if (x->rank != y->rank) return x->rank < y->rank ? -1 : 1;
    if (x->order != y->order) return x->order < y->order ? -1 : 1;
    return strcmp(x->path, y->path);
}

static int file_cmp(const void *a, const void *b) {
    return strcmp(((const filerec *)a)->rel, ((const filerec *)b)->rel);
}

static u32 fnv32(const char *s) {
    u32 h = 2166136261u;
    for (; *s; s++) h = (h ^ (u8)*s) * 16777619u;
    return h;
}

/* ---- names --------------------------------------------------------------- */

/* One run of 1..16 hex digits; returns the end, or NULL. */
static const char *hex_run(const char *p, u64 *out, int *digits) {
    u64 v = 0;
    int n = 0;
    for (;; p++, n++) {
        int c = (unsigned char)*p, d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else break;
        v = (v << 4) | (u64)d;
    }
    *out = v;
    *digits = n;
    return n >= 1 && n <= 16 ? p : NULL;
}

/* "hash[-cluthash][-rWxH]-bits.png".  Returns 1, or 0 for some other file. */
static int parse_name(const char *base, ps2_texrep_name *out) {
    u64 part[3];
    int digits[3], n = 0;
    const char *p = base;
    out->region_w = out->region_h = 0;
    while (n < 3) {
        if (*p == 'r' && n && !out->region_w && !out->region_h) {
            char *end;
            unsigned long w = strtoul(p + 1, &end, 10);
            if (end == p + 1 || *end != 'x' || w > 1024) return 0;
            p = end + 1;
            unsigned long h = strtoul(p, &end, 10);
            if (end == p || *end != '-' || h > 1024 || (!w && !h)) return 0;
            out->region_w = (u32)w;
            out->region_h = (u32)h;
            p = end + 1;
            continue;
        }
        p = hex_run(p, &part[n], &digits[n]);
        if (!p) return 0;
        n++;
        if (*p != '-') break;
        p++;
    }
    if (n < 2 || SDL_strcasecmp(p, ".png") || digits[n - 1] != 8) return 0;
    out->tex_hash = part[0];
    out->has_clut = n == 3;
    out->clut_hash = n == 3 ? part[1] : 0;
    out->bits = (u32)part[n - 1] & ~(1u << 14);      /* an unused bit */
    return 1;
}

/* A file in a "terrain" folder, named by 16 hex digits. */
static int parse_terrain(const char *rel, const char *base, u64 *tile) {
    int in_terrain = 0, digits = 0;
    for (const char *p = rel; p < base;) {
        size_t n = strcspn(p, "/\\");
        if (n == 7 && !SDL_strncasecmp(p, "terrain", 7)) in_terrain = 1;
        p += n + 1u;
    }
    if (!in_terrain) return 0;
    const char *end = hex_run(base, tile, &digits);
    return end && digits == 16 && (!SDL_strcasecmp(end, ".jpg")
                                   || !SDL_strcasecmp(end, ".jpeg")
                                   || !SDL_strcasecmp(end, ".png"));
}

/* The PCSX2-style stem of a name, as packs spell it. */
static void name_stem(const ps2_texrep_name *n, char *out, size_t size) {
    char clut[24] = "", region[32] = "";
    if (n->has_clut)
        snprintf(clut, sizeof clut, "-%llx", (unsigned long long)n->clut_hash);
    if (n->region_w || n->region_h)
        snprintf(region, sizeof region, "-r%ux%u", n->region_w, n->region_h);
    snprintf(out, size, "%llx%s%s-%08x", (unsigned long long)n->tex_hash, clut,
             region, n->bits);
}

/* The size a PCSX2 name stands for. */
static void name_size(const ps2_texrep_name *n, u32 *w, u32 *h) {
    *w = n->region_w ? n->region_w : 1u << ((n->bits >> 6) & 15u);
    *h = n->region_h ? n->region_h : 1u << ((n->bits >> 10) & 15u);
}

/* ---- reading the folder ------------------------------------------------- */

/* The size from a JPEG's frame header. */
static int jpeg_size(SDL_IOStream *io, u32 *w, u32 *h) {
    u8 b[9];
    if (SDL_SeekIO(io, 2, SDL_IO_SEEK_SET) < 0) return 0;
    for (int segment = 0; segment < 64; segment++) {
        if (SDL_ReadIO(io, b, 4) != 4 || b[0] != 0xFF) return 0;
        u32 marker = b[1], len = (u32)b[2] << 8 | b[3];
        if (len < 2) return 0;
        if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4
            && marker != 0xC8 && marker != 0xCC) {
            if (len < 7 || SDL_ReadIO(io, b, 5) != 5) return 0;
            *h = (u32)b[1] << 8 | b[2];
            *w = (u32)b[3] << 8 | b[4];
            return 1;
        }
        if (SDL_SeekIO(io, (Sint64)len - 2, SDL_IO_SEEK_CUR) < 0) return 0;
    }
    return 0;
}

/* The size from the file's header: enough to plan memory without decoding. */
static int read_size(const char *path, u32 *w, u32 *h) {
    u8 head[24];
    int ok = 0;
    SDL_IOStream *io = SDL_IOFromFile(path, "rb");
    if (io && SDL_ReadIO(io, head, sizeof head) == sizeof head) {
        int got = 0;
        if (!memcmp(head, "\x89PNG\r\n\x1a\n", 8) && !memcmp(head + 12, "IHDR", 4)) {
            *w = (u32)head[16] << 24 | (u32)head[17] << 16 | (u32)head[18] << 8 | head[19];
            *h = (u32)head[20] << 24 | (u32)head[21] << 16 | (u32)head[22] << 8 | head[23];
            got = 1;
        } else if (head[0] == 0xFF && head[1] == 0xD8) {
            got = jpeg_size(io, w, h);
        }
        ok = got && *w && *h && *w <= 4096 && *h <= 4096;
    }
    if (io) SDL_CloseIO(io);
    return ok;
}

typedef struct {
    filerec *v;
    u32 n, cap;
    const char *dir;
} flist;

static void flist_add(flist *l, const char *rel, u64 size, u64 mtime) {
    if (l->n == l->cap) {
        u32 nc = l->cap ? l->cap * 2u : 1024u;
        filerec *nv = (filerec *)realloc(l->v, (size_t)nc * sizeof *nv);
        if (!nv) return;
        l->v = nv;
        l->cap = nc;
    }
    size_t dl = strlen(l->dir), len = dl + strlen(rel) + 2u;
    char *path = (char *)malloc(len);
    if (!path) return;
    snprintf(path, len, "%s/%s", l->dir, rel);
    filerec *f = &l->v[l->n++];
    memset(f, 0, sizeof *f);
    f->path = path;
    f->rel = path + dl + 1u;
    f->size = size;
    f->mtime = mtime;
}

#ifdef _WIN32
static void walk(flist *l, const char *rel, int depth) {
    char pat[2048], name[1024], sub[2048];
    wchar_t wpat[2048];
    WIN32_FIND_DATAW fd;
    snprintf(pat, sizeof pat, "%s/%s%s*", l->dir, rel, *rel ? "/" : "");
    if (!MultiByteToWideChar(CP_UTF8, 0, pat, -1, wpat, 2048)) return;
    HANDLE h = FindFirstFileExW(wpat, FindExInfoBasic, &fd, FindExSearchNameMatch,
                                NULL, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, sizeof name,
                                 NULL, NULL))
            continue;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", name);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!*rel && (name[0] == '_' || name[0] == '.')) continue;
            /* A linked pack folder is fine; links further down are not
             * followed, so a loop cannot form. */
            if (depth && (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            if (depth < 16) walk(l, sub, depth + 1);
        } else if (!*rel && !SDL_strncasecmp(name, "priority.txt", 12)) {
            continue;                 /* ours to write: not a pack file */
        } else {
            u64 size = (u64)fd.nFileSizeHigh << 32 | fd.nFileSizeLow;
            u64 t = (u64)fd.ftLastWriteTime.dwHighDateTime << 32
                    | fd.ftLastWriteTime.dwLowDateTime;
            flist_add(l, sub, size, t);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}
#else
typedef struct { flist *l; const char *rel; int depth; } walk_ctx;
static void walk(flist *l, const char *rel, int depth);
static SDL_EnumerationResult SDLCALL walk_one(void *ud, const char *dname, const char *name) {
    walk_ctx *c = (walk_ctx *)ud;
    char sub[2048], full[3072];
    SDL_PathInfo pi;
    (void)dname;
    snprintf(sub, sizeof sub, "%s%s%s", c->rel, *c->rel ? "/" : "", name);
    snprintf(full, sizeof full, "%s/%s", c->l->dir, sub);
    if (!SDL_GetPathInfo(full, &pi)) return SDL_ENUM_CONTINUE;
    if (pi.type == SDL_PATHTYPE_DIRECTORY) {
        if (!*c->rel && (name[0] == '_' || name[0] == '.')) return SDL_ENUM_CONTINUE;
        if (c->depth < 16) walk(c->l, sub, c->depth + 1);
    } else if (pi.type == SDL_PATHTYPE_FILE
               && (*c->rel || SDL_strncasecmp(name, "priority.txt", 12))) {
        flist_add(c->l, sub, pi.size, (u64)pi.modify_time);
    }
    return SDL_ENUM_CONTINUE;
}
static void walk(flist *l, const char *rel, int depth) {
    char path[2048];
    walk_ctx c = { l, rel, depth };
    snprintf(path, sizeof path, "%s/%s", l->dir, rel);
    SDL_EnumerateDirectory(path, walk_one, &c);
}
#endif

/* priority.txt: one folder a line, the first highest; '#' starts a comment
 * line; "-name" lists a pack that is switched off. */
typedef struct {
    char name[PS2_TEXPACK_MAX][96];
    u8 on[PS2_TEXPACK_MAX];
    u32 n;
    char comments[2048];     /* the comment lines, kept when it is rewritten */
} prio;

static void read_priority(const char *dir, prio *p) {
    char path[1100], line[256];
    memset(p, 0, sizeof *p);
    snprintf(path, sizeof path, "%s/priority.txt", dir);
    SDL_IOStream *io = SDL_IOFromFile(path, "rb");
    if (!io) return;
    size_t n = 0;
    for (;;) {
        char c = 0;
        int more = SDL_ReadIO(io, &c, 1) == 1;
        if (more && c != '\n') {
            if (n + 1u < sizeof line) line[n++] = c;
            continue;
        }
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ' || line[n - 1] == '\t'
                     || line[n - 1] == '/' || line[n - 1] == '\\'))
            n--;
        line[n] = 0;
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '#') {
            size_t used = strlen(p->comments);
            snprintf(p->comments + used, sizeof p->comments - used, "%s\n", s);
        } else if (*s) {
            int on = *s != '-';
            if (!on) s++;
            while (*s == ' ' || *s == '\t') s++;
            size_t len = strlen(s);
            int dup = 0;
            for (u32 i = 0; i < p->n; i++) dup |= !SDL_strcasecmp(p->name[i], s);
            if (len && len < sizeof p->name[0] && !dup && p->n < PS2_TEXPACK_MAX) {
                memcpy(p->name[p->n], s, len + 1u);
                p->on[p->n++] = (u8)on;
            }
        }
        n = 0;
        if (!more) break;
    }
    SDL_CloseIO(io);
}

static int write_priority(const char *dir, const prio *p) {
    char path[1100], tmp[1100];
    snprintf(path, sizeof path, "%s/priority.txt", dir);
    snprintf(tmp, sizeof tmp, "%s/priority.txt.tmp", dir);
    FILE *f = fopen(tmp, "wb");
    if (!f) return 0;
    if (p->comments[0]) fputs(p->comments, f);
    else
        fputs("# Texture packs, highest priority first.  A line \"-name\" switches a "
              "pack off.\n# Written by the settings menu (Textures tab).\n", f);
    for (u32 i = 0; i < p->n; i++) fprintf(f, "%s%s\n", p->on[i] ? "" : "-", p->name[i]);
    int ok = !ferror(f);
    ok &= fclose(f) == 0;
    return ok && SDL_RenamePath(tmp, path);
}

/* pack.toml: key = "value" lines, all optional.  Unknown keys are counted. */
static void read_meta(const char *dir, pack *pk) {
    char path[1300], line[512];
    ps2_texpack_info *in = &pk->info;
    snprintf(path, sizeof path, "%s/%s/pack.toml", dir, in->name);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    in->has_meta = 1;
    int section = 0;                  /* 0 top or [pack], 1 [alpha_files], 2 other */
    while (fgets(line, sizeof line, f)) {
        char *s = line, *eq, *v, *e;
        if (!SDL_strncmp(s, "\xEF\xBB\xBF", 3)) s += 3;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '[') {
            section = !SDL_strncasecmp(s, "[alpha_files]", 13) ? 1
                      : !SDL_strncasecmp(s, "[pack]", 6) ? 0 : 2;
            continue;
        }
        if (*s == '#' || *s == '\r' || *s == '\n' || !*s || section == 2) continue;
        eq = strchr(s, '=');
        if (!eq) { in->meta_problems++; continue; }
        for (e = eq; e > s && (e[-1] == ' ' || e[-1] == '\t'); e--) {}
        *e = 0;
        v = eq + 1;
        while (*v == ' ' || *v == '\t') v++;
        if (*v == '"' || *v == '\'') {
            char q = *v++, *o = v, *i = v;
            for (; *i && *i != q; i++) {
                if (*i == '\\' && q == '"' && i[1]) {
                    i++;
                    *o++ = *i == 'n' ? ' ' : *i;
                } else {
                    *o++ = *i;
                }
            }
            *o = 0;
        } else {
            char *h = strchr(v, '#');
            if (h) *h = 0;
            for (e = v + strlen(v); e > v && (e[-1] == ' ' || e[-1] == '\t'
                                            || e[-1] == '\r' || e[-1] == '\n'); e--) {}
            *e = 0;
        }
        if (*s == '"' || *s == '\'') {           /* a quoted key */
            size_t kl = strlen(s);
            if (kl >= 2 && s[kl - 1] == s[0]) { s[kl - 1] = 0; s++; }
        }
        if (section == 1) {
            int full = !SDL_strcasecmp(v, "full-255");
            if (!full && SDL_strcasecmp(v, "pcsx2-128")) { in->meta_problems++; continue; }
            if (!pk->alpha_names) {
                pk->alpha_names = (char (*)[72])calloc(ALPHA_FILES_MAX, 72);
                pk->alpha_modes = (u8 *)calloc(ALPHA_FILES_MAX, 1);
            }
            if (pk->alpha_names && pk->alpha_modes && pk->nalpha < ALPHA_FILES_MAX
                && strlen(s) < 72) {
                snprintf(pk->alpha_names[pk->nalpha], 72, "%s", s);
                pk->alpha_modes[pk->nalpha++] = (u8)full;
            } else {
                in->meta_problems++;
            }
            continue;
        }
#define META(k, field) else if (!SDL_strcasecmp(s, k)) snprintf(in->field, sizeof in->field, "%s", v)
        if (0) {}
        META("name", title);
        META("author", author);
        META("version", version);
        META("source", source);
        META("licence", licence);
        META("license", licence);
        META("licence_note", licence);
        META("notes", notes);
        META("note", notes);
#undef META
        else if (!SDL_strcasecmp(s, "alpha") || !SDL_strcasecmp(s, "alpha_convention")) {
            if (!SDL_strcasecmp(v, "full-255")) in->full_alpha = 1;
            else if (!SDL_strcasecmp(v, "pcsx2-128")) in->full_alpha = 0;
            else in->meta_problems++;
        } else if (!SDL_strcasecmp(s, "priority")) {
            in->priority_hint = atoi(v);
        } else {
            in->meta_problems++;
        }
    }
    fclose(f);
}

static int pack_pos_cmp(const void *a, const void *b) {
    const pack *x = (const pack *)a, *y = (const pack *)b;
    return x->info.position < y->info.position ? -1 : x->info.position > y->info.position;
}

/* Which pack wins when several hold the same name.
 *   1. Packs listed in priority.txt, in its order (first highest).
 *   2. xbox-buttons, unless priority.txt places it: a general pack carries the
 *      same button prompt names and must not undo the user's choice.
 *   3. Everything else, by pack.toml's priority (higher first), then by name.
 * Packs of 3 share one rank: where both ground schemes have a tile, the terrain
 * one wins a tie (ps2_texrep_prefer). */
static void order_packs(texindex *ix, const prio *pr) {
    u32 unlisted[PS2_TEXPACK_MAX], nu = 0;
    for (u32 i = 0; i < ix->npacks; i++) {
        pack *pk = &ix->packs[i];
        pk->info.enabled = 1;
        pk->info.listed = 0;
        pk->info.movable = pk->info.name[0] != 0;
        for (u32 k = 0; k < pr->n && pk->info.movable; k++)
            if (!SDL_strcasecmp(pk->info.name, pr->name[k])) {
                pk->info.listed = 1;
                pk->info.enabled = pr->on[k];
                pk->rank = k;
                pk->info.position = k;
            }
        if (!pk->info.listed) unlisted[nu++] = i;
    }
    /* Unlisted: buttons first, then hint, then name; loose files last. */
    for (u32 a = 1; a < nu; a++)
        for (u32 b = a; b > 0; b--) {
            const pack *x = &ix->packs[unlisted[b - 1]], *y = &ix->packs[unlisted[b]];
            int xb = !SDL_strcasecmp(x->info.name, "xbox-buttons");
            int yb = !SDL_strcasecmp(y->info.name, "xbox-buttons");
            int before = !x->info.movable ? 0 : !y->info.movable ? 1
                         : xb != yb ? xb
                         : x->info.priority_hint != y->info.priority_hint
                             ? x->info.priority_hint > y->info.priority_hint
                         : strcmp(x->info.name, y->info.name) <= 0;
            if (before) break;
            u32 t = unlisted[b - 1];
            unlisted[b - 1] = unlisted[b];
            unlisted[b] = t;
        }
    for (u32 k = 0; k < nu; k++) {
        pack *pk = &ix->packs[unlisted[k]];
        pk->info.position = RANK_LISTED_MAX + k;
        pk->rank = !SDL_strcasecmp(pk->info.name, "xbox-buttons") ? RANK_BUTTONS
                                                                  : RANK_OTHER;
    }
    for (u32 i = 0; i < ix->npacks; i++) ix->packs[i].order = ix->packs[i].info.position;
}

static void quality_add(ps2_texpack_quality *q, u32 w, u32 h, u32 fw, u32 fh,
                        u32 max_scale) {
    if (w < fw || h < fh) { q->smaller++; return; }
    int integral = !(w % fw) && !(h % fh);
    u32 sx = w / fw, sy = h / fh;
    if ((u64)w * fh != (u64)h * fw) q->aspect++;
    if (w > fw * max_scale || h > fh * max_scale) q->shrunk++;
    if (!integral || sx != sy) q->hist[PS2_TEXPACK_NON_INT]++;
    else if (sx == 1) q->hist[PS2_TEXPACK_1X]++;
    else if (sx == 2) q->hist[PS2_TEXPACK_2X]++;
    else if (sx == 4) q->hist[PS2_TEXPACK_4X]++;
    else q->hist[PS2_TEXPACK_OTHER_INT]++;
}

static u32 max_scale_now(void) {
    const char *e = getenv("PS2_TEXREP_MAX_SCALE");
    int v = e && atoi(e) > 0 ? atoi(e) : ps2_cfg.texture_max_scale;
    return v < 1 ? 1u : v > 8 ? 8u : (u32)v;
}

/* PS2_TEXREP_ALPHA_DETECT=0: every file takes its pack's stated convention
 * (pcsx2-128 without a pack.toml), as before files were looked at one by one. */
static int alpha_detect(void) {
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("PS2_TEXREP_ALPHA_DETECT");
        v = !(e && *e == '0');
    }
    return v;
}

static void free_index(texindex *ix) {
    if (!ix) return;
    for (u32 i = 0; i < ix->nfiles; i++) free(ix->files[i].path);
    for (u32 i = 0; i < ix->nentries; i++) free(ix->entries[i].rgba);
    for (u32 p = 0; p < ix->npacks; p++) {
        free(ix->packs[p].alpha_names);
        free(ix->packs[p].alpha_modes);
    }
    free(ix->files);
    free(ix->entries);
    free(ix->tiles);
    free(ix->region_sizes);
    free(ix->keys);
    free(ix);
}

static u64 file_key(const filerec *f, int alpha) {
    return ps2_texrep_hash(f->path, strlen(f->path)) ^ (f->size * 0x9E3779B97F4A7C15ull)
           ^ (f->mtime * 0xC2B2AE3D27D4EB4Full) ^ (u64)alpha;
}

/* Reads the folder into a new index.  `prev` (may be NULL) is the index in
 * use: unchanged files keep its header sizes, and changes are counted
 * against it.  Runs without the lock; prev cannot go away meanwhile (only the
 * result of this build replaces it). */
static texindex *build(const char *dir, const texindex *prev, int heads) {
    u64 t0 = SDL_GetTicksNS();
    texindex *ix = (texindex *)calloc(1, sizeof *ix);
    if (!ix) return NULL;
    flist l = { NULL, 0, 0, dir };
    prio pr;
    u32 max_scale = max_scale_now();
    walk(&l, "", 0);
    ix->files = l.v;
    ix->nfiles = l.n;
    if (ix->nfiles) qsort(ix->files, ix->nfiles, sizeof *ix->files, file_cmp);
    read_priority(dir, &pr);

    /* Packs, and what each file is. */
    for (u32 i = 0; i < ix->nfiles; i++) {
        filerec *f = &ix->files[i];
        size_t top = strcspn(f->rel, "/\\");
        char pname[96] = "";
        if (f->rel[top]) {
            if (top >= sizeof pname) top = sizeof pname - 1u;
            memcpy(pname, f->rel, top);
            pname[top] = 0;
        }
        u32 p = 0;
        while (p < ix->npacks && strcmp(ix->packs[p].info.name, pname)) p++;
        if (p == ix->npacks) {
            if (ix->npacks == PS2_TEXPACK_MAX) {
                static int said;
                if (!said++) ps2_log("texpack: more than %u packs; the rest are not read",
                                     PS2_TEXPACK_MAX);
                f->pack = 0xFFFF;
                continue;
            }
            memset(&ix->packs[p], 0, sizeof ix->packs[p]);
            snprintf(ix->packs[p].info.name, sizeof ix->packs[p].info.name, "%s", pname);
            ix->packs[p].tag = fnv32(pname) | 1u;
            ix->npacks++;
        }
        f->pack = (u16)p;
        const char *base = strrchr(f->rel, '/');
        base = base ? base + 1 : f->rel;
        const char *dot = strrchr(base, '.');
        f->ext = dot && !SDL_strcasecmp(dot, ".png") ? E_PNG
                 : dot && (!SDL_strcasecmp(dot, ".jpg") || !SDL_strcasecmp(dot, ".jpeg"))
                     ? E_JPG : E_OTHER;
        if (pname[0] && !SDL_strcasecmp(f->rel + strlen(pname) + 1u, "pack.toml"))
            f->kind = K_META;
        else if (parse_terrain(f->rel, base, &f->tile)) f->kind = K_TERRAIN;
        else if (parse_name(base, &f->nm))
            f->kind = f->nm.region_w || f->nm.region_h ? K_REGION : K_PCSX2;
        else f->kind = f->ext == E_OTHER ? K_OTHER : K_INVALID;
    }
    for (u32 p = 0; p < ix->npacks; p++)
        if (ix->packs[p].info.name[0]) read_meta(dir, &ix->packs[p]);
    order_packs(ix, &pr);
    {   /* Number the packs in priority order. */
        pack *tmp = (pack *)malloc(sizeof ix->packs);
        u16 map[PS2_TEXPACK_MAX];
        if (tmp) {
            memcpy(tmp, ix->packs, sizeof ix->packs);
            u32 idx[PS2_TEXPACK_MAX];
            for (u32 p = 0; p < ix->npacks; p++) idx[p] = p;
            for (u32 a = 1; a < ix->npacks; a++)
                for (u32 b = a; b > 0 && pack_pos_cmp(&tmp[idx[b - 1]], &tmp[idx[b]]) > 0; b--) {
                    u32 t = idx[b - 1]; idx[b - 1] = idx[b]; idx[b] = t;
                }
            for (u32 k = 0; k < ix->npacks; k++) {
                ix->packs[k] = tmp[idx[k]];
                map[idx[k]] = (u16)k;
            }
            for (u32 i = 0; i < ix->nfiles; i++)
                if (ix->files[i].pack < ix->npacks) ix->files[i].pack = map[ix->files[i].pack];
            free(tmp);
        }
    }
    /* Each file's alpha convention: pack.toml's [alpha_files], else found
     * from the pixels at load, with the pack's value where they do not say. */
    for (u32 i = 0; i < ix->nfiles; i++) {
        filerec *f = &ix->files[i];
        if (f->pack >= ix->npacks) continue;
        const pack *pk = &ix->packs[f->pack];
        f->alpha = (u8)(pk->info.full_alpha ? ALPHA_AUTO_FULL : ALPHA_AUTO_PCSX2);
        if (!pk->nalpha) continue;
        const char *base = strrchr(f->rel, '/');
        base = base ? base + 1 : f->rel;
        size_t stem = strcspn(base, ".");
        for (u32 k = 0; k < pk->nalpha; k++)
            if ((!SDL_strcasecmp(pk->alpha_names[k], base)
                 || (strlen(pk->alpha_names[k]) == stem
                     && !SDL_strncasecmp(pk->alpha_names[k], base, stem)))) {
                f->alpha = pk->alpha_modes[k] ? ALPHA_FIXED_FULL : ALPHA_FIXED_PCSX2;
                break;
            }
    }

    /* Changes, and header sizes (kept from before where the file is the same). */
    {
        u32 j = 0, np = prev ? prev->nfiles : 0;
        for (u32 i = 0; i < ix->nfiles; i++) {
            filerec *f = &ix->files[i];
            int c = 1;
            while (j < np && (c = strcmp(prev->files[j].rel, f->rel)) < 0) {
                ix->removed++;
                if (prev->files[j].pack < prev->npacks) {
                    const char *pn = prev->packs[prev->files[j].pack].info.name;
                    for (u32 p = 0; p < ix->npacks; p++)
                        if (!strcmp(ix->packs[p].info.name, pn)) ix->packs[p].info.removed++;
                }
                j++;
            }
            const filerec *o = j < np && !c ? &prev->files[j] : NULL;
            if (o) j++;
            f->change = !prev ? 0 : !o ? 1 : o->size != f->size || o->mtime != f->mtime ? 2 : 0;
            if (prev && f->change == 1) ix->added++;
            if (f->change == 2) ix->changed++;
            if (f->pack < ix->npacks) {
                ps2_texpack_info *in = &ix->packs[f->pack].info;
                in->added += prev && f->change == 1;
                in->changed += f->change == 2;
            }
            if (f->kind == K_PCSX2 || f->kind == K_REGION) {
                if (o && !f->change && o->head) {
                    f->head = o->head;
                    f->w = o->w;
                    f->h = o->h;
                } else if (heads) {
                    f->head = read_size(f->path, &f->w, &f->h) ? 1 : -1;
                    ix->heads_read++;
                }
            }
        }
        for (; j < np; j++) {
            ix->removed++;
            if (prev->files[j].pack < prev->npacks) {
                const char *pn = prev->packs[prev->files[j].pack].info.name;
                for (u32 p = 0; p < ix->npacks; p++)
                    if (!strcmp(ix->packs[p].info.name, pn)) ix->packs[p].info.removed++;
            }
        }
    }

    /* Per-pack counts. */
    for (u32 i = 0; i < ix->nfiles; i++) {
        const filerec *f = &ix->files[i];
        if (f->pack >= ix->npacks) continue;
        ps2_texpack_info *in = &ix->packs[f->pack].info;
        in->files++;
        in->bytes += f->size;
        in->png += f->ext == E_PNG;
        in->jpg += f->ext == E_JPG;
        in->other += f->ext == E_OTHER;
        in->pcsx2 += f->kind == K_PCSX2 || f->kind == K_REGION;
        in->region += f->kind == K_REGION;
        in->terrain += f->kind == K_TERRAIN;
        in->invalid += f->kind == K_INVALID;
        if (f->kind == K_PCSX2 || f->kind == K_REGION) {
            u32 fw, fh;
            name_size(&f->nm, &fw, &fh);
            if (f->head < 0) in->files_q.unreadable++;
            else if (f->head > 0) {           /* 0: not read yet (first read) */
                quality_add(&in->files_q, f->w, f->h, fw, fh, max_scale);
                in->overrides += f->w == fw && f->h == fh;
            }
        }
    }
    for (u32 p = 0; p < ix->npacks; p++) {
        ps2_texpack_info *in = &ix->packs[p].info;
        char *s = in->scheme;
        size_t n = sizeof in->scheme;
        s[0] = 0;
        if (in->pcsx2 > in->overrides)
            snprintf(s + strlen(s), n - strlen(s), "PCSX2 names%s",
                     in->region ? " (with regions)" : "");
        if (in->overrides)
            snprintf(s + strlen(s), n - strlen(s), "%ssame-size overrides", s[0] ? ", " : "");
        if (in->terrain)
            snprintf(s + strlen(s), n - strlen(s), "%sterrain tiles", s[0] ? ", " : "");
        if (in->invalid)
            snprintf(s + strlen(s), n - strlen(s), "%s%u unknown names", s[0] ? ", " : "",
                     in->invalid);
        if (!s[0]) snprintf(s, n, "no textures");
    }

    /* The names of the packs switched on. */
    ix->entries = (entry *)calloc((size_t)ix->nfiles + 1u, sizeof *ix->entries);
    ix->tiles = (entry *)calloc((size_t)ix->nfiles + 1u, sizeof *ix->tiles);
    for (u32 i = 0; ix->entries && ix->tiles && i < ix->nfiles; i++) {
        const filerec *f = &ix->files[i];
        if (f->pack >= ix->npacks || !ix->packs[f->pack].info.enabled) continue;
        const pack *pk = &ix->packs[f->pack];
        entry *e;
        if (f->kind == K_TERRAIN) e = &ix->tiles[ix->ntiles++];
        else if (f->kind == K_PCSX2 || f->kind == K_REGION) e = &ix->entries[ix->nentries++];
        else continue;
        e->name = f->nm;
        e->tile = f->tile;
        e->path = f->path;
        e->path_hash = ps2_texrep_hash(f->path, strlen(f->path));
        e->alpha = f->alpha;
        e->key = file_key(f, e->alpha);
        e->rank = pk->rank;
        e->order = pk->order;
        e->pack = f->pack;
        if (f->head > 0) {                       /* known: no need to read again */
            e->w = f->w;
            e->h = f->h;
            e->size_state = 1;
        }
    }
    if (ix->nentries) {
        u32 keep = 1;
        qsort(ix->entries, ix->nentries, sizeof *ix->entries, entry_cmp);
        for (u32 i = 1; i < ix->nentries; i++) {
            if (!name_cmp(&ix->entries[i].name, &ix->entries[keep - 1u].name)) {
                ix->duplicates++;
                continue;
            }
            ix->entries[keep++] = ix->entries[i];
        }
        ix->nentries = keep;
    }
    if (ix->ntiles) {
        /* One tile is often in several map folders: keep one of each. */
        u32 keep = 1;
        qsort(ix->tiles, ix->ntiles, sizeof *ix->tiles, tile_cmp);
        for (u32 i = 1; i < ix->ntiles; i++) {
            if (ix->tiles[i].tile == ix->tiles[keep - 1u].tile) {
                ix->duplicates++;
                continue;
            }
            ix->tiles[keep++] = ix->tiles[i];
        }
        ix->ntiles = keep;
    }
    for (u32 i = 0; i < ix->nentries; i++) {
        const ps2_texrep_name *n = &ix->entries[i].name;
        int region = n->region_w || n->region_h;
        ix->bits_used[n->bits & 0x3FFFu] |= region ? PS2_TEXREP_REGION : PS2_TEXREP_WHOLE;
        ix->region_files += region;
        ix->packs[ix->entries[i].pack].info.in_use++;
    }
    for (u32 i = 0; i < ix->ntiles; i++) ix->packs[ix->tiles[i].pack].info.in_use++;
    if (ix->region_files)
        ix->region_sizes = (u64 *)malloc(ix->region_files * sizeof *ix->region_sizes);
    for (u32 i = 0; ix->region_sizes && i < ix->nentries; i++) {
        const ps2_texrep_name *n = &ix->entries[i].name;
        if (n->region_w || n->region_h)
            ix->region_sizes[ix->nregion_sizes++] = region_key(n->bits, n->region_w,
                                                               n->region_h);
    }
    if (ix->nregion_sizes)
        qsort(ix->region_sizes, ix->nregion_sizes, sizeof *ix->region_sizes, u64_cmp);
    ix->keys = (u64 *)malloc(((size_t)ix->nentries + ix->ntiles + 1u) * sizeof *ix->keys);
    for (u32 i = 0; ix->keys && i < ix->nentries; i++) ix->keys[ix->nkeys++] = ix->entries[i].key;
    for (u32 i = 0; ix->keys && i < ix->ntiles; i++) ix->keys[ix->nkeys++] = ix->tiles[i].key;
    if (ix->nkeys) qsort(ix->keys, ix->nkeys, sizeof *ix->keys, u64_cmp);
    ix->config = 0x5EED;
    for (u32 p = 0; p < ix->npacks; p++) {
        const pack *pk = &ix->packs[p];
        ix->config = (ix->config ^ fnv32(pk->info.name)) * 0x100000001B3ull;
        ix->config = (ix->config ^ (pk->info.enabled | (u64)pk->rank << 1
                                    | (u64)pk->order << 12
                                    | (u64)pk->info.full_alpha << 30))
                     * 0x100000001B3ull;
    }
    ix->partial = !heads;
    ix->ms = (double)(SDL_GetTicksNS() - t0) / 1e6;
    return ix;
}

/* ---- swapping indexes ---------------------------------------------------- */

static pack_session *sess_of(const char *name) {
    for (u32 i = 0; i < nsess; i++)
        if (!strcmp(sess[i].name, name)) return &sess[i];
    if (nsess >= sizeof sess / sizeof sess[0]) return NULL;
    snprintf(sess[nsess].name, sizeof sess[nsess].name, "%s", name);
    return &sess[nsess++];
}

/* Whether path hash h was used this session; with `add`, it is now. */
static int used_has(u64 h, int add) {
    if (!used_set) {
        if (!add) return 0;
        used_set = (u64 *)calloc(USED_SLOTS, sizeof *used_set);
        if (!used_set) return 0;
    }
    if (!h) h = 1;
    u32 i = (u32)(h >> 40) & (USED_SLOTS - 1u);
    while (used_set[i]) {
        if (used_set[i] == h) return 1;
        i = (i + 1u) & (USED_SLOTS - 1u);
    }
    if (add && nused < USED_SLOTS - USED_SLOTS / 4u) {
        used_set[i] = h;
        nused++;
    }
    return 0;
}

static void clock_now(char *out, size_t n) {
    time_t t = time(NULL);
    strftime(out, n, "%H:%M:%S", localtime(&t));
}

static void log_pack(const pack *pk) {
    const ps2_texpack_info *in = &pk->info;
    const ps2_texpack_quality *q = &in->files_q;
    ps2_log("texpack: '%s'%s%s, position %u: %u files (%u PNG, %u JPG, %u other, %.0f MB); "
            "%s; %u PCSX2 names (%u regions, %u same-size), %u terrain tiles, %u unknown "
            "names; %u win their name",
            in->name[0] ? in->name : "(loose files)", in->enabled ? "" : " OFF",
            in->listed ? " (priority.txt)" : "", in->position, in->files, in->png,
            in->jpg, in->other, (double)in->bytes / 1048576.0, in->scheme, in->pcsx2,
            in->region, in->overrides, in->terrain, in->invalid, in->in_use);
    if (in->pcsx2 && in->files_q.hist[0] + in->files_q.hist[1] + in->files_q.hist[2]
                     + in->files_q.hist[3] + in->files_q.hist[4] + q->smaller + q->unreadable)
        ps2_log("texpack: '%s' file sizes against the original: 1x %u, 2x %u, 4x %u, "
                "other whole %u, not whole %u; aspect differs %u, above the %ux limit %u, "
                "smaller %u, unreadable %u", in->name, q->hist[0], q->hist[1], q->hist[2],
                q->hist[3], q->hist[4], q->aspect, max_scale_now(), q->shrunk, q->smaller,
                q->unreadable);
    if (in->has_meta)
        ps2_log("texpack: '%s' pack.toml: name '%s', author '%s', version '%s', alpha %s, "
                "priority %d%s%s", in->name, in->title, in->author, in->version,
                in->full_alpha ? "full-255" : "pcsx2-128", in->priority_hint,
                pk->nalpha ? ", per-file alpha entries" : "",
                in->meta_problems ? " (some lines not understood)" : "");
}

/* Called with the lock held, on the GS thread (or at the first use). */
static void install_locked(texindex *ix, int first) {
    texindex *old = cur;
    cur = ix;
    st.files = ix->nentries;
    st.region_files = ix->region_files;
    st.duplicates = ix->duplicates;
    st.terrain_files = ix->ntiles;
    /* Files already used this session count as such. */
    for (u32 pass = 0; pass < 2; pass++) {
        entry *v = pass ? ix->tiles : ix->entries;
        u32 n = pass ? ix->ntiles : ix->nentries;
        for (u32 i = 0; i < n; i++)
            if (used_has(v[i].path_hash, 0)) {
                v[i].counted = 1;
                ix->packs[v[i].pack].info.matched_now++;
            }
    }
    char clock[16];
    clock_now(clock, sizeof clock);
    if (first)
        snprintf(last_scan, sizeof last_scan, "read at %s in %.0f ms", clock, ix->ms);
    else
        snprintf(last_scan, sizeof last_scan, "read again at %s in %.0f ms: %u added, "
                 "%u removed, %u changed", clock, ix->ms, ix->added, ix->removed,
                 ix->changed);
    ps2_log("texpack: at %s, field %llu: %s '%s': %u packs, %u names in use, %u terrain "
            "tiles (%u region names, %u duplicate names); %.0f ms, %u file headers read%s",
            clock, field_now, first ? "read" : "read again", dir_name, ix->npacks,
            ix->nentries, ix->ntiles, ix->region_files, ix->duplicates, ix->ms,
            ix->heads_read, ix->partial ? " (sizes follow)" : "");
    if (!first)
        ps2_log("texpack: since the last read %u files added, %u removed, %u changed",
                ix->added, ix->removed, ix->changed);
    for (u32 p = 0; p < ix->npacks; p++) {
        const ps2_texpack_info *in = &ix->packs[p].info;
        if (!first && in->added + in->removed + in->changed)
            ps2_log("texpack: '%s': %u added, %u removed, %u changed", in->name,
                    in->added, in->removed, in->changed);
        log_pack(&ix->packs[p]);
    }
    free_index(old);
}

static int key_kept(u64 key, void *ctx) {
    const texindex *ix = (const texindex *)ctx;
    return ix->nkeys && bsearch(&key, ix->keys, ix->nkeys, sizeof key, u64_cmp) != NULL;
}

static void *build_main(void *arg) {
    (void)arg;
    SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
    pthread_mutex_lock(&lock);
    const texindex *prev = cur;
    int automatic = scan_auto;
    pthread_mutex_unlock(&lock);
    texindex *ix = build(dir_name, prev, 1);
    pthread_mutex_lock(&lock);
    if (ix && automatic && prev && !ix->added && !ix->removed && !ix->changed
        && ix->config == prev->config) {
        free_index(ix);               /* nothing changed: keep what is in use */
        ix = NULL;
    }
    if (ix) pending = ix;
    building = 0;
    pthread_mutex_unlock(&lock);
    return NULL;
}

/* One build at a time, and none while a result waits: the build compares
 * against `cur`, which only its own result replaces. */
static void start_build_locked(int automatic) {
    pthread_t th;
    if (building || pending) {
        want_scan = 1;
        return;
    }
    want_scan = 0;
    scan_auto = automatic;
    building = 1;
    if (pthread_create(&th, NULL, build_main, NULL)) {
        building = 0;
        ps2_log("texpack: could not start reading the packs");
        return;
    }
    pthread_detach(th);
}

static void scan_locked(void) {
    if (scanned) return;
    scanned = 1;
    const char *e = getenv("PS2_TEXREP_DIR");
    snprintf(dir_name, sizeof dir_name, "%s", e && *e ? e : "texture_replacements");
    ps2_texseen_set_dir(dir_name);
    /* At once, without opening any file (as before packs were counted), so
     * the game does not wait; the file sizes follow from the background. */
    texindex *ix = build(dir_name, NULL, 0);
    if (ix) {
        install_locked(ix, 1);
        start_build_locked(0);
    }
}

/* ---- test hook: PS2_TEXPACK_CYCLE=<fields> ------------------------------ */

/* Every <fields> the next of four set-ups, written to priority.txt as the menu
 * would: 0 all on, first order; 1 the order reversed, the first pack off;
 * 2 all off; 3 all on, reversed. */
static void cycle_locked(unsigned long long field) {
    static long every = -1;
    static unsigned long long last_step = ~0ull;
    static prio base;
    static int have_base;
    if (every < 0) {
        const char *e = getenv("PS2_TEXPACK_CYCLE");
        every = e ? strtol(e, NULL, 0) : 0;
    }
    if (every <= 0 || !cur) return;
    unsigned long long step = field / (unsigned long long)every;
    if (step == last_step) return;
    last_step = step;
    if (!have_base) {
        have_base = 1;
        read_priority(dir_name, &base);
        base.n = 0;
        for (u32 p = 0; p < cur->npacks; p++)
            if (cur->packs[p].info.movable && base.n < PS2_TEXPACK_MAX)
                snprintf(base.name[base.n++], sizeof base.name[0], "%s",
                         cur->packs[p].info.name);
    }
    prio pr = base;
    u32 k = (u32)(step % 4u);
    for (u32 i = 0; i < pr.n; i++) {
        u32 from = k == 1 || k == 3 ? pr.n - 1u - i : i;
        snprintf(pr.name[i], sizeof pr.name[i], "%s", base.name[from]);
        pr.on[i] = k == 2 ? 0 : k == 1 ? from != 0 : 1;
    }
    char clock[16];
    ps2_texhd_status hd;
    ps2_texhd_get_status(&hd);
    clock_now(clock, sizeof clock);
    ps2_log("texpack: at %s, field %llu: HD before the step: %u assets, %u resident, "
            "%.0f MB, %u retired so far (%u while decoding or uploading, %u queued)",
            clock, field, hd.assets, hd.resident, hd.resident_mb, hd.retired,
            hd.retired_busy, hd.retired_queued);
    ps2_log("texpack: at %s, field %llu: cycle step %llu (%s)", clock, field, step,
            k == 0 ? "all on, first order" : k == 1 ? "reversed, first pack off"
            : k == 2 ? "all off" : "all on, reversed");
    if (!write_priority(dir_name, &pr)) ps2_log("texpack: could not write priority.txt");
    start_build_locked(0);
}

int ps2_texpack_autoscan_forced(void) {
    const char *e = getenv("PS2_TEXPACK_AUTOSCAN");
    return e && *e;
}

int ps2_texpack_autoscan(void) {
    const char *e = getenv("PS2_TEXPACK_AUTOSCAN");
    return e && *e ? atoi(e) != 0 : ps2_cfg.texture_pack_autoscan != 0;
}

int ps2_texrep_poll(unsigned long long field) {
    static u64 next_auto;
    static int last_record = -1, last_auto = -1, last_panel = -1, last_shade = -1;
    int swapped = 0;
    char clock[16];
    ps2_texseen_poll(field);
    pthread_mutex_lock(&lock);
    field_now = field;
    scan_locked();
    cycle_locked(field);
    int panel = ps2_cfg.texture_panel_fix;
    if (panel != last_panel) {
        /* The GS asks for every name again, and the panel's texture comes back
         * as a separate asset with or without the fill. */
        if (last_panel >= 0) {
            clock_now(clock, sizeof clock);
            u32 n = panel ? 0u
                : ps2_texhd_retire_flags(PS2_TEXHD_PANEL_FILL, PS2_TEXHD_PANEL_FILL, NULL);
            ps2_log("texpack: at %s, field %llu: pause-menu and radar shade: %s (%u flat "
                    "versions released)", clock, field,
                    panel == 2 ? "flat on the pause menu, the pack's on the radar"
                    : panel ? "flat" : "as the pack made it", n);
            swapped = 1;
        }
        last_panel = panel;
    }
    int shade = ps2_cfg.texture_ground_shade != 0;
    if (shade != last_shade) {
        if (last_shade >= 0) {
            clock_now(clock, sizeof clock);
            /* Ground tiles (PS2_TEXHD_GAME_ALPHA) made for the other setting. */
            double mb = 0.0;
            u32 n = ps2_texhd_retire_flags(PS2_TEXHD_GAME_ALPHA | PS2_TEXHD_GAME_SHADE,
                                           shade ? PS2_TEXHD_GAME_ALPHA
                                                 : PS2_TEXHD_GAME_ALPHA | PS2_TEXHD_GAME_SHADE,
                                           &mb);
            ps2_log("texpack: at %s, field %llu: the game's shading on ground tiles %s (%u "
                    "ground tiles of the other setting released, %.0f MB)",
                    clock, field, shade ? "on" : "off", n, mb);
            swapped = 1;
        }
        last_shade = shade;
    }
    int autoscan = ps2_texpack_autoscan();
    if (autoscan != last_auto) {
        if (last_auto >= 0 || autoscan) {
            clock_now(clock, sizeof clock);
            ps2_log("texpack: at %s, field %llu: looking for changed packs every 5 s %s%s",
                    clock, field, autoscan ? "on" : "off",
                    ps2_texpack_autoscan_forced() ? " (PS2_TEXPACK_AUTOSCAN)" : "");
        }
        last_auto = autoscan;
    }
    if (autoscan) {
        u64 now = SDL_GetTicks();
        if (now >= next_auto) {
            if (next_auto && !building && !pending) start_build_locked(1);
            next_auto = now + 5000u;
        }
    }
    if (pending) {
        texindex *ix = pending;
        double mb = 0.0;
        pending = NULL;
        u32 n = ps2_texhd_retire(key_kept, ix, &mb);
        install_locked(ix, 0);
        ps2_texhd_status hd;
        ps2_texhd_get_status(&hd);
        ps2_log("texpack: %u larger replacements dropped (%.0f MB on the GPU); the game's "
                "own textures stand in until the new ones load; HD now %u assets, %u "
                "resident, %.0f MB", n, mb, hd.assets, hd.resident, hd.resident_mb);
        swapped = 1;
    }
    if (want_scan && !building && !pending) start_build_locked(scan_auto);
    pthread_mutex_unlock(&lock);
    int rec = ps2_texpack_record();
    if (rec != last_record) {
        if (last_record >= 0 || rec) {
            clock_now(clock, sizeof clock);
            ps2_log("texpack: at %s, field %llu: seen-texture index %s%s", clock, field,
                    rec ? "on" : "off",
                    ps2_texpack_record_forced() ? " (PS2_TEXREP_RECORD)" : "");
        }
        if (last_record > 0 && !rec) ps2_texseen_flush();
        /* Recording needs every name worked out again, and so does stopping
         * (the GS kept answers that assumed it). */
        if (last_record >= 0) swapped = 1;
        last_record = rec;
    }
    return swapped;
}

/* ---- the pack list, for the menu ---------------------------------------- */

u32 ps2_texpack_list(ps2_texpack_info *out, u32 max) {
    u32 n = 0;
    pthread_mutex_lock(&lock);
    scan_locked();
    for (u32 p = 0; cur && p < cur->npacks && n < max; p++) {
        const pack *pk = &cur->packs[p];
        out[n] = pk->info;
        pack_session *s = sess_of(pk->info.name);
        if (s) {
            out[n].matched = s->matched;
            out[n].matched_q = s->q;
        }
        ps2_texhd_tag_status t;
        ps2_texhd_tag_stats(pk->tag, &t);
        out[n].alpha_differs = t.alpha_differs;
        out[n].alpha_suspect = t.alpha_suspect;
        out[n].decoded = t.decoded;
        n++;
    }
    pthread_mutex_unlock(&lock);
    return n;
}

const char *ps2_texpack_dir(void) {
    pthread_mutex_lock(&lock);
    scan_locked();
    pthread_mutex_unlock(&lock);
    return dir_name;
}

int ps2_texpack_busy(void) {
    pthread_mutex_lock(&lock);
    int r = building || pending || want_scan;
    pthread_mutex_unlock(&lock);
    return r;
}

void ps2_texpack_last_scan(char *text, size_t n) {
    pthread_mutex_lock(&lock);
    snprintf(text, n, "%s", last_scan);
    pthread_mutex_unlock(&lock);
}

void ps2_texpack_rescan(void) {
    char clock[16];
    clock_now(clock, sizeof clock);
    pthread_mutex_lock(&lock);
    scan_locked();
    ps2_log("texpack: at %s, field %llu: rescan asked for", clock, field_now);
    start_build_locked(0);
    pthread_mutex_unlock(&lock);
}

/* The packs' order as shown, with their switches, as priority.txt lines. */
static void current_order_locked(prio *pr) {
    read_priority(dir_name, pr);
    pr->n = 0;
    for (u32 p = 0; cur && p < cur->npacks; p++)
        if (cur->packs[p].info.movable && pr->n < PS2_TEXPACK_MAX) {
            snprintf(pr->name[pr->n], sizeof pr->name[0], "%s", cur->packs[p].info.name);
            pr->on[pr->n++] = (u8)cur->packs[p].info.enabled;
        }
}

int ps2_texpack_set_enabled(const char *name, int on) {
    prio pr;
    int ok = 0, found = -1, ranked = 0;
    char clock[16];
    if (!*name) return 0;
    clock_now(clock, sizeof clock);
    pthread_mutex_lock(&lock);
    scan_locked();
    read_priority(dir_name, &pr);
    for (u32 i = 0; i < pr.n; i++) {
        if (!SDL_strcasecmp(pr.name[i], name)) found = (int)i;
        else ranked |= pr.on[i];
    }
    if (found >= 0 && !on) {
        pr.on[found] = 0;
    } else if (found >= 0) {
        /* Back on.  Where nothing else is ordered, the line goes, so the pack
         * takes its usual place (and the terrain tie rule) again. */
        if (ranked) pr.on[found] = 1;
        else {
            memmove(pr.name[found], pr.name[found + 1],
                    (pr.n - (u32)found - 1u) * sizeof pr.name[0]);
            memmove(&pr.on[found], &pr.on[found + 1], pr.n - (u32)found - 1u);
            pr.n--;
        }
    } else if (!on && pr.n < PS2_TEXPACK_MAX && strlen(name) < sizeof pr.name[0]) {
        snprintf(pr.name[pr.n], sizeof pr.name[0], "%s", name);
        pr.on[pr.n++] = 0;
    }
    ok = write_priority(dir_name, &pr);
    ps2_log("texpack: at %s, field %llu: '%s' switched %s%s", clock, field_now, name,
            on ? "on" : "off", ok ? "" : " (could not write priority.txt)");
    if (ok) start_build_locked(0);
    pthread_mutex_unlock(&lock);
    return ok;
}

int ps2_texpack_move(const char *name, int delta) {
    prio pr;
    int ok = 0, at = -1;
    char clock[16];
    clock_now(clock, sizeof clock);
    pthread_mutex_lock(&lock);
    scan_locked();
    current_order_locked(&pr);
    for (u32 i = 0; i < pr.n; i++)
        if (!SDL_strcasecmp(pr.name[i], name)) at = (int)i;
    int to = at + (delta < 0 ? -1 : 1);
    if (at >= 0 && to >= 0 && to < (int)pr.n) {
        char t[96];
        u8 o = pr.on[at];
        memcpy(t, pr.name[at], sizeof t);
        memcpy(pr.name[at], pr.name[to], sizeof t);
        memcpy(pr.name[to], t, sizeof t);
        pr.on[at] = pr.on[to];
        pr.on[to] = o;
        ok = write_priority(dir_name, &pr);
        ps2_log("texpack: at %s, field %llu: '%s' moved %s, to position %d%s", clock,
                field_now, name, delta < 0 ? "up" : "down", to,
                ok ? "" : " (could not write priority.txt)");
        if (ok) start_build_locked(0);
    }
    pthread_mutex_unlock(&lock);
    return ok;
}

/* ---- lookups --------------------------------------------------------------- */

static entry *entry_of(int id) {
    if (!cur) return NULL;
    if (id >= TERRAIN_ID)
        return (u32)(id - TERRAIN_ID) < cur->ntiles ? &cur->tiles[id - TERRAIN_ID] : NULL;
    return id >= 0 && (u32)id < cur->nentries ? &cur->entries[id] : NULL;
}

static int names_wanted_locked(void) {
    if (names_state < 0) {
        const char *e = getenv("PS2_TEXNAMES");
        names_state = 0;
        if (e && *e) {
            names_file = fopen(e, "w");
            names_seen = (u64 *)calloc(NAME_SLOTS, sizeof *names_seen);
            names_state = names_file && names_seen;
        }
    }
    return names_state || ps2_texseen_on();
}

static int on_locked(void) {
    return ps2_cfg.texture_replacements && cur;
}

int ps2_texrep_wanted(void) {
    pthread_mutex_lock(&lock);
    scan_locked();
    int r = names_wanted_locked() || (on_locked() && (cur->nentries || cur->ntiles));
    pthread_mutex_unlock(&lock);
    return r;
}

int ps2_texrep_wants_region(u32 bits, u32 region_w, u32 region_h) {
    pthread_mutex_lock(&lock);
    scan_locked();
    int r = names_wanted_locked();
    if (!r && on_locked()) {
        u64 key = region_key(bits, region_w, region_h);
        r = (cur->ntiles && (bits & 63u) == 0x13u && region_w == 64u && region_h == 64u)
            || (cur->nregion_sizes && bsearch(&key, cur->region_sizes, cur->nregion_sizes,
                                              sizeof key, u64_cmp));
    }
    pthread_mutex_unlock(&lock);
    return r;
}

int ps2_texrep_wants(u32 bits) {
    pthread_mutex_lock(&lock);
    scan_locked();
    int r = names_wanted_locked() ? PS2_TEXREP_WHOLE | PS2_TEXREP_REGION
            : on_locked() ? cur->bits_used[bits & 0x3FFFu] : 0;
    if (on_locked() && cur->ntiles && (bits & 63u) == 0x13u)
        r |= PS2_TEXREP_REGION;       /* a ground tile is a region of a T8 page */
    pthread_mutex_unlock(&lock);
    return r;
}

void ps2_texrep_get_status(ps2_texrep_status *out) {
    pthread_mutex_lock(&lock);
    scan_locked();
    *out = st;
    pthread_mutex_unlock(&lock);
}

static void log_name_locked(const ps2_texrep_name *n, u32 w, u32 h) {
    if (names_state <= 0) return;
    u64 id = n->tex_hash ^ (n->clut_hash * 0x9E3779B97F4A7C15ull) ^ n->bits;
    if (!id) id = 1;
    u32 i = (u32)(id >> 20) & (NAME_SLOTS - 1u);
    while (names_seen[i]) {
        if (names_seen[i] == id) return;
        i = (i + 1u) & (NAME_SLOTS - 1u);
    }
    if (nnames_seen >= NAME_SLOTS - NAME_SLOTS / 4u) return;
    names_seen[i] = id;
    nnames_seen++;
    char stem[96];
    name_stem(n, stem, sizeof stem);
    fprintf(names_file, "%s.png %ux%u\n", stem, w, h);
    fflush(names_file);
}

static int size_locked(entry *en) {
    if (en->size_state) return en->size_state > 0;
    en->size_state = read_size(en->path, &en->w, &en->h) ? 1 : -1;
    if (en->size_state < 0) {
        st.unreadable++;
        ps2_log("texrep: could not read '%s'", en->path);
    }
    return en->size_state > 0;
}

/* The first use of a file in this index: counted for its pack, once a
 * session. */
static void first_use_locked(entry *en, u32 full_w, u32 full_h) {
    en->counted = 1;
    if (used_has(en->path_hash, 1)) return;
    cur->packs[en->pack].info.matched_now++;
    pack_session *s = sess_of(cur->packs[en->pack].info.name);
    if (!s) return;
    s->matched++;
    if (en->size_state > 0) {
        quality_add(&s->q, en->w, en->h, full_w, full_h, max_scale_now());
        if ((u64)en->w * full_h != (u64)en->h * full_w || en->w % full_w || en->h % full_h)
            ps2_log("texpack: odd size: '%s' is %ux%u for %ux%u", en->path, en->w, en->h,
                    full_w, full_h);
    } else {
        s->q.unreadable++;
    }
}

int ps2_texrep_lookup(const ps2_texrep_name *name, u32 full_w, u32 full_h, int *seen) {
    int found = -1;
    pthread_mutex_lock(&lock);
    scan_locked();
    names_wanted_locked();
    log_name_locked(name, full_w, full_h);
    if (on_locked() && cur->nentries) {
        u32 lo = 0, hi = cur->nentries;
        while (lo < hi) {
            u32 mid = lo + (hi - lo) / 2u;
            int c = name_cmp(name, &cur->entries[mid].name);
            if (!c) { found = (int)mid; break; }
            if (c < 0) hi = mid; else lo = mid + 1u;
        }
    }
    int same = 0;
    if (found >= 0) {
        entry *en = &cur->entries[found];
        int first = !en->counted;
        if (first) {
            st.matched++;
            size_locked(en);
            first_use_locked(en, full_w, full_h);
        }
        if (!size_locked(en)) {
            found = -1;
        } else if (en->w < full_w || en->h < full_h) {
            if (first) st.wrong_size++;
            found = -1;
        } else {
            same = en->w == full_w && en->h == full_h;
            if (first) {
                if (!same) st.larger++;
                ps2_log("texrep: using '%s' (%ux%u for %ux%u)", en->path,
                        en->w, en->h, full_w, full_h);
            }
        }
    }
    if (seen) {
        *seen = -1;
        if (ps2_texseen_on()) {
            char stem[96];
            name_stem(name, stem, sizeof stem);
            *seen = ps2_texseen_note(stem, same ? PS2_SEEN_OVERRIDE
                                     : name->region_w || name->region_h ? PS2_SEEN_REGION
                                     : PS2_SEEN_PCSX2,
                                     full_w, full_h, name->bits & 63u);
        }
    }
    pthread_mutex_unlock(&lock);
    return found;
}

/* Same-size files are written into the decoded texture, so their alpha is
 * converted here: PS2 alpha (128 opaque) doubled, unless the file, or
 * pack.toml, says it holds ordinary 0..255 alpha. */
static void load_locked(entry *en) {
    en->state = -1;
    SDL_Surface *raw = SDL_LoadPNG(en->path);
    SDL_Surface *img = raw ? SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32) : NULL;
    if (img && (u32)img->w == en->w && (u32)img->h == en->h) {
        en->rgba = (u8 *)malloc((size_t)en->w * en->h * 4u);
        if (en->rgba) {
            for (u32 y = 0; y < en->h; y++)
                memcpy(en->rgba + (size_t)y * en->w * 4u,
                       (const u8 *)img->pixels + (size_t)y * (size_t)img->pitch,
                       (size_t)en->w * 4u);
            size_t n = (size_t)en->w * en->h;
            int stated = en->alpha == ALPHA_AUTO_FULL || en->alpha == ALPHA_FIXED_FULL;
            u32 hi = 0, mid = 0;
            int full = ps2_texhd_alpha_full(en->rgba, n, stated, &hi, &mid);
            if (en->alpha >= ALPHA_FIXED_PCSX2 || !alpha_detect()) full = stated;
            if (!full)
                for (size_t i = 3; i < n * 4u; i += 4)
                    en->rgba[i] = en->rgba[i] >= 127 ? 255 : (u8)(en->rgba[i] * 2);
            ps2_log("texrep: '%s' alpha taken as %s (%u texels 129..254, %u 120..128%s)",
                    en->path, full ? "0..255" : "PS2 0..128", hi, mid,
                    en->alpha >= ALPHA_FIXED_PCSX2 ? ", as pack.toml says"
                    : !alpha_detect() ? ", PS2_TEXREP_ALPHA_DETECT=0" : "");
            en->state = 1;
        }
    }
    SDL_DestroySurface(img);
    SDL_DestroySurface(raw);
    if (en->state < 0) {
        st.unreadable++;
        ps2_log("texrep: could not read '%s'", en->path);
    }
}

int ps2_texrep_same_size(int id, u32 full_w, u32 full_h) {
    pthread_mutex_lock(&lock);
    int r = cur && id >= 0 && (u32)id < cur->nentries && cur->entries[id].w == full_w
            && cur->entries[id].h == full_h;
    pthread_mutex_unlock(&lock);
    return r;
}

u32 ps2_texrep_apply_same(int id, u32 full_w, u32 full_h,
                          u8 *rgba, u32 tw, u32 th) {
    u32 applied = 0;
    pthread_mutex_lock(&lock);
    if (cur && id >= 0 && (u32)id < cur->nentries) {
        entry *en = &cur->entries[id];
        if (en->state == 0) load_locked(en);
        if (en->state == 1 && en->w == full_w && en->h == full_h
            && tw <= en->w && th <= en->h) {
            /* An alpha mask (only 128 and 255) stays the game's own: see
             * ps2_texhd_set_original. */
            int mask = 1;
            for (size_t i = 3; mask && i < (size_t)tw * th * 4u; i += 4)
                mask = rgba[i] == 128 || rgba[i] == 255;
            for (u32 y = 0; y < th; y++) {
                u8 *d = rgba + (size_t)y * tw * 4u;
                const u8 *src = en->rgba + (size_t)y * en->w * 4u;
                if (!mask) {
                    memcpy(d, src, (size_t)tw * 4u);
                    continue;
                }
                for (u32 x = 0; x < tw; x++) memcpy(d + x * 4u, src + x * 4u, 3);
            }
            /* The file's path, size, time, and alpha convention; never 0. */
            applied = (u32)((en->key * 0x9E3779B97F4A7C15ull) >> 32) | 1u;
        }
    }
    pthread_mutex_unlock(&lock);
    return applied;
}

/* Shaded panels the game draws by stretching a small box of a texture over a
 * large area in thin strips: the pause menu's and the radar's background.  A
 * pack that upscaled the box with transparent texels round it shows the strips'
 * edges as a grid of lines; ps2_texhd_set_panel draws the box flat instead.
 * A texture is known by its pack name's hashes; the box is in its texels. */
static const struct {
    u64 tex_hash, clut_hash;
    u32 bits, full_w, full_h, x, y, w, h, margin;
} panels[] = {
    { 0x3E8F6EC4D213C29Bull, 0x3F77326B1A5CB26Aull, 0x2214u, 256u, 256u,
      160u, 52u, 4u, 10u, 3u },        /* HUD sheet: pause menu and radar shade */
};

static int panel_of(const entry *en, u32 full_w, u32 full_h) {
    if (ps2_cfg.texture_panel_fix <= 0) return -1;
    for (int i = 0; i < (int)(sizeof panels / sizeof panels[0]); i++)
        if (en->name.tex_hash == panels[i].tex_hash && en->name.has_clut
            && en->name.clut_hash == panels[i].clut_hash && en->name.bits == panels[i].bits
            && full_w == panels[i].full_w && full_h == panels[i].full_h)
            return i;
    return -1;
}

u32 ps2_texrep_ref(int id, u32 full_w, u32 full_h, u32 x, u32 y, u32 w, u32 h,
                   int region, u64 palette) {
    u32 ref = 0;
    pthread_mutex_lock(&lock);
    const entry *en = entry_of(id);
    if (en && en->size_state > 0) {
        u32 flags = region ? PS2_TEXHD_CLAMP : 0u;
        u32 variant = 0;
        if (en->alpha == ALPHA_AUTO_FULL || en->alpha == ALPHA_FIXED_FULL)
            flags |= PS2_TEXHD_FULL_ALPHA;
        if (en->alpha >= ALPHA_FIXED_PCSX2 || !alpha_detect())
            flags |= PS2_TEXHD_ALPHA_FIXED;
        /* A ground file knows nothing of the game's alpha, and one tile may be
         * drawn with several palettes, each with its own water mask. */
        if (id >= TERRAIN_ID) {
            flags |= PS2_TEXHD_GAME_ALPHA;
            if (ps2_cfg.texture_ground_shade) flags |= PS2_TEXHD_GAME_SHADE;
            variant = (u32)(palette ^ (palette >> 32));
        }
        int panel = id < TERRAIN_ID ? panel_of(en, full_w, full_h) : -1;
        /* 1: flat everywhere.  2: the pack's file for most draws, and a flat
         * version beside it that the renderer gives wide draws only. */
        const int both = panel >= 0 && ps2_cfg.texture_panel_fix == 2;
        if (panel >= 0 && !both) flags |= PS2_TEXHD_PANEL_FILL;
        ref = ps2_texhd_ref(en->key, en->path, cur->packs[en->pack].tag, en->w, en->h,
                            full_w, full_h, x, y, w, h, flags, variant);
        u32 fill = both && ref
            ? ps2_texhd_ref(en->key, en->path, cur->packs[en->pack].tag, en->w, en->h,
                            full_w, full_h, x, y, w, h, flags | PS2_TEXHD_PANEL_FILL,
                            variant)
            : (panel >= 0 ? ref : 0u);
        if (fill)
            ps2_texhd_set_panel(fill, panels[panel].x, panels[panel].y, panels[panel].w,
                                panels[panel].h, panels[panel].margin);
        if (both && fill) ps2_texhd_set_alt(ref, fill);
    }
    pthread_mutex_unlock(&lock);
    return ref;
}

int ps2_texrep_has_terrain(void) {
    pthread_mutex_lock(&lock);
    scan_locked();
    int r = (on_locked() && cur->ntiles) || ps2_texseen_on();
    pthread_mutex_unlock(&lock);
    return r;
}

int ps2_texrep_lookup_terrain(const u8 *indices, int *seen) {
    u64 tile = 0xCBF29CE484222325ull;
    int found = -1;
    for (u32 i = 0; i < 4096u; i++) tile = (tile ^ indices[i]) * 0x100000001B3ull;
    pthread_mutex_lock(&lock);
    scan_locked();
    if (on_locked()) {
        u32 lo = 0, hi = cur->ntiles;
        while (lo < hi) {
            u32 mid = lo + (hi - lo) / 2u;
            if (cur->tiles[mid].tile == tile) { found = (int)mid; break; }
            if (tile < cur->tiles[mid].tile) hi = mid; else lo = mid + 1u;
        }
    }
    st.terrain_lookups++;
    if (found >= 0) {
        entry *en = &cur->tiles[found];
        st.terrain_hits++;
        if (!en->counted) {
            st.terrain_matched++;
            size_locked(en);
            first_use_locked(en, 64u, 64u);
        }
        found = size_locked(en) && en->w >= 64u && en->h >= 64u
                ? TERRAIN_ID + found : -1;
    }
    if (seen) {
        *seen = -1;
        if (ps2_texseen_on()) {
            char stem[24];
            snprintf(stem, sizeof stem, "%016llX", (unsigned long long)tile);
            *seen = ps2_texseen_note(stem, PS2_SEEN_TERRAIN, 64u, 64u, 0x13u);
        }
    }
    pthread_mutex_unlock(&lock);
    return found;
}

/* Where both schemes have a ground tile, the terrain pack wins a tie: it
 * covers whole maps, and mixing two packs' tiles would show.  priority.txt can
 * put the other folder first. */
int ps2_texrep_prefer(int pcsx2_id, int terrain_id) {
    pthread_mutex_lock(&lock);
    const entry *a = entry_of(pcsx2_id), *b = entry_of(terrain_id);
    int r = !a ? terrain_id : !b ? pcsx2_id
            : a->rank < b->rank ? pcsx2_id : terrain_id;
    pthread_mutex_unlock(&lock);
    return r;
}

void ps2_texrep_report(void) {
    static ps2_texpack_info info[PS2_TEXPACK_MAX];
    u32 n = ps2_texpack_list(info, PS2_TEXPACK_MAX);
    for (u32 i = 0; i < n; i++) {
        const ps2_texpack_info *in = &info[i];
        const ps2_texpack_quality *q = &in->matched_q;
        if (!in->files) continue;
        ps2_log("texpack: '%s' this session: %u files used (%u of the %u in use now, so "
                "%u never), sizes 1x %u, 2x %u, 4x %u, other whole %u, not whole %u; aspect "
                "differs %u, shrunk %u, smaller %u; larger files decoded %u, alpha far from "
                "the original's %u, alpha unlike the pack's stated convention %u",
                in->name[0] ? in->name : "(loose files)", in->matched, in->matched_now,
                in->in_use, in->in_use - in->matched_now, q->hist[0], q->hist[1],
                q->hist[2], q->hist[3], q->hist[4], q->aspect, q->shrunk, q->smaller,
                in->decoded, in->alpha_differs, in->alpha_suspect);
    }
    ps2_texseen_flush();
    if (ps2_texseen_on()) {
        u32 rows, fresh;
        ps2_texseen_counts(&rows, &fresh);
        ps2_log("texseen: %u names in the index, %u new this session", rows, fresh);
    }
}
