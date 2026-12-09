/* Texture replacement.  See ps2_texrep.h.
 *
 * Files go anywhere under the replacements folder (default
 * texture_replacements; PS2_TEXREP_DIR moves it), named as PCSX2 names them:
 *     TEXhash[-CLUThash]-bits.png
 * The folder is read once, at first use.  PS2_TEXNAMES=<file> writes every
 * different name the game's textures produce, for comparing with a pack.
 *
 * This is written from a description of PCSX2's naming, not from its code. */
#include "ps2_texrep.h"
#include "ps2_settings.h"

#define XXH_INLINE_ALL
#include "xxhash.h"

#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    ps2_texrep_name name;
    char *path;
    u8 *rgba;             /* loaded on first use; alpha already scaled */
    u32 w, h;
    int state;            /* 0 not loaded, 1 loaded, -1 unreadable */
    int counted;
} entry;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int scanned;
static entry *entries;
static u32 nentries;
static u8 bits_used[1u << 14];        /* by format and size */
static ps2_texrep_status st;

static int names_state = -1;
static FILE *names_file;
#define NAME_SLOTS (1u << 16)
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
    return 0;
}

static int entry_cmp(const void *a, const void *b) {
    const entry *x = (const entry *)a, *y = (const entry *)b;
    int c = name_cmp(&x->name, &y->name);
    return c ? c : strcmp(x->path, y->path);
}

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

/* "hash-bits.png" or "hash-cluthash-bits.png".  Returns 1, 0 for some other
 * file, or -1 for a region name. */
static int parse_name(const char *base, ps2_texrep_name *out) {
    u64 part[3];
    int digits[3], n = 0;
    const char *p = base;
    while (n < 3) {
        if (*p == 'r' && n) return -1;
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

static void scan_locked(void) {
    if (scanned) return;
    scanned = 1;
    const char *e = getenv("PS2_TEXREP_DIR");
    const char *dir = e && *e ? e : "texture_replacements";
    int count = 0;
    char **list = SDL_GlobDirectory(dir, NULL, 0, &count);
    if (!list) return;
    entries = (entry *)calloc((size_t)count + 1u, sizeof *entries);
    for (int i = 0; entries && i < count; i++) {
        const char *base = strrchr(list[i], '/');
        const char *back = strrchr(list[i], '\\');
        if (back && (!base || back > base)) base = back;
        base = base ? base + 1 : list[i];
        ps2_texrep_name nm;
        int r = parse_name(base, &nm);
        if (r < 0) st.skipped_region++;
        if (r <= 0) continue;
        size_t len = strlen(dir) + strlen(list[i]) + 2u;
        char *path = (char *)malloc(len);
        if (!path) break;
        snprintf(path, len, "%s/%s", dir, list[i]);
        entries[nentries].name = nm;
        entries[nentries].path = path;
        nentries++;
    }
    SDL_free(list);
    if (nentries) {
        u32 keep = 1;
        qsort(entries, nentries, sizeof *entries, entry_cmp);
        for (u32 i = 1; i < nentries; i++) {
            if (!name_cmp(&entries[i].name, &entries[keep - 1u].name)) {
                st.duplicates++;
                free(entries[i].path);
                continue;
            }
            entries[keep++] = entries[i];
        }
        nentries = keep;
    }
    for (u32 i = 0; i < nentries; i++)
        bits_used[entries[i].name.bits & 0x3FFFu] = 1;
    st.files = nentries;
    if (nentries || st.skipped_region)
        ps2_log("texrep: %u replacements in '%s' (%u duplicate names, %u region "
                "names not supported)", nentries, dir, st.duplicates,
                st.skipped_region);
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
    return names_state;
}

int ps2_texrep_wanted(void) {
    pthread_mutex_lock(&lock);
    scan_locked();
    int r = names_wanted_locked() || (ps2_cfg.texture_replacements && nentries);
    pthread_mutex_unlock(&lock);
    return r;
}

int ps2_texrep_wants(u32 bits) {
    pthread_mutex_lock(&lock);
    scan_locked();
    int r = names_wanted_locked()
            || (ps2_cfg.texture_replacements && bits_used[bits & 0x3FFFu]);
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
    if (n->has_clut)
        fprintf(names_file, "%llx-%llx-%08x.png %ux%u\n",
                (unsigned long long)n->tex_hash,
                (unsigned long long)n->clut_hash, n->bits, w, h);
    else
        fprintf(names_file, "%llx-%08x.png %ux%u\n",
                (unsigned long long)n->tex_hash, n->bits, w, h);
    fflush(names_file);
}

/* PCSX2 pack pixels stand for PS2 values, where alpha 128 is opaque; the
 * renderer's decoded textures have alpha doubled, so do the same here. */
static void load_locked(entry *en) {
    en->state = -1;
    SDL_Surface *raw = SDL_LoadPNG(en->path);
    SDL_Surface *img = raw ? SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32) : NULL;
    if (img && img->w > 0 && img->h > 0 && img->w <= 4096 && img->h <= 4096) {
        en->w = (u32)img->w;
        en->h = (u32)img->h;
        en->rgba = (u8 *)malloc((size_t)en->w * en->h * 4u);
        if (en->rgba) {
            for (u32 y = 0; y < en->h; y++)
                memcpy(en->rgba + (size_t)y * en->w * 4u,
                       (const u8 *)img->pixels + (size_t)y * (size_t)img->pitch,
                       (size_t)en->w * 4u);
            for (size_t i = 3; i < (size_t)en->w * en->h * 4u; i += 4)
                en->rgba[i] = en->rgba[i] >= 128 ? 255 : (u8)(en->rgba[i] * 2);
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

int ps2_texrep_apply(const ps2_texrep_name *name, u32 full_w, u32 full_h,
                     u8 *rgba, u32 tw, u32 th) {
    int applied = 0;
    pthread_mutex_lock(&lock);
    scan_locked();
    if (names_wanted_locked()) log_name_locked(name, full_w, full_h);
    if (ps2_cfg.texture_replacements && nentries) {
        entry probe = { 0 };
        probe.name = *name;
        u32 lo = 0, hi = nentries;
        entry *en = NULL;
        while (lo < hi) {
            u32 mid = lo + (hi - lo) / 2u;
            int c = name_cmp(&probe.name, &entries[mid].name);
            if (!c) { en = &entries[mid]; break; }
            if (c < 0) hi = mid; else lo = mid + 1u;
        }
        if (en) {
            int first = !en->counted;
            if (first) { en->counted = 1; st.matched++; }
            if (en->state == 0) load_locked(en);
            if (en->state == 1) {
                if (en->w != full_w || en->h != full_h) {
                    if (first) st.wrong_size++;
                    /* Its pixels will never be used: let them go. */
                    free(en->rgba);
                    en->rgba = NULL;
                    en->state = -2;
                } else if (tw <= en->w && th <= en->h) {
                    for (u32 y = 0; y < th; y++)
                        memcpy(rgba + (size_t)y * tw * 4u,
                               en->rgba + (size_t)y * en->w * 4u, (size_t)tw * 4u);
                    applied = 1;
                    if (first) ps2_log("texrep: using '%s'", en->path);
                }
            }
        }
    }
    pthread_mutex_unlock(&lock);
    return applied;
}
