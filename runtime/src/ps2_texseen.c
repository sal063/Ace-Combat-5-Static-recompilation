/* The seen-texture index.  See ps2_texseen.h. */
#include "ps2_texseen.h"
#include "ps2_game.h"
#include "ps2_settings.h"

#include <SDL3/SDL.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ROWS   (1u << 18)
#define SLOTS      (1u << 19)          /* hash slots: twice the rows */
#define WRITE_EVERY 3600ull            /* fields, about a minute */

typedef struct {
    char name[64];
    u8 kind, psm;
    u16 w, h;
    u64 base, session;                 /* count from the file, and since */
    u64 first;                         /* first field; ~0 unknown */
} row;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char dir[1024] = "texture_replacements";
static row *rows;
static u32 nrows, fresh, cap;
static u32 *slots;                     /* row + 1, 0 empty */
static int loaded, dirty, full_said;
static unsigned long long field_now, written_at;

static const char *const KIND[] = { "pcsx2", "region", "terrain", "override" };

static int env_record(void) {
    static int v = -2;
    if (v == -2) {
        const char *e = getenv("PS2_TEXREP_RECORD");
        v = e && *e ? atoi(e) != 0 : -1;
    }
    return v;
}

int ps2_texpack_record_forced(void) { return env_record() >= 0; }
int ps2_texpack_record(void) {
    int e = env_record();
    return e >= 0 ? e : ps2_cfg.record_seen_textures != 0;
}

void ps2_texseen_set_dir(const char *d) {
    pthread_mutex_lock(&lock);
    snprintf(dir, sizeof dir, "%s", d);
    pthread_mutex_unlock(&lock);
}

static void file_path(char *out, size_t n, int tmp) {
    snprintf(out, n, "%s/_index/" PS2_GAME_ID "_seen.csv%s", dir, tmp ? ".tmp" : "");
}

static u32 name_hash(const char *s) {
    u32 h = 2166136261u;
    for (; *s; s++) h = (h ^ (u8)*s) * 16777619u;
    return h;
}

static int find_locked(const char *name, u32 *slot_out) {
    u32 i = name_hash(name) & (SLOTS - 1u);
    while (slots[i]) {
        if (!strcmp(rows[slots[i] - 1u].name, name)) { *slot_out = i; return (int)slots[i] - 1; }
        i = (i + 1u) & (SLOTS - 1u);
    }
    *slot_out = i;
    return -1;
}

static int add_locked(const char *name, int kind, u32 w, u32 h, u32 psm) {
    u32 slot;
    int r = find_locked(name, &slot);
    if (r >= 0) return r;
    if (nrows >= MAX_ROWS || strlen(name) >= sizeof rows[0].name) {
        if (!full_said) {
            full_said = 1;
            ps2_log("texseen: the index is full (%u names); no more are added", nrows);
        }
        return -1;
    }
    if (nrows == cap) {
        u32 ncap = cap ? cap * 2u : 4096u;
        row *nr = (row *)realloc(rows, (size_t)ncap * sizeof *rows);
        if (!nr) return -1;
        rows = nr;
        cap = ncap;
    }
    row *x = &rows[nrows];
    memset(x, 0, sizeof *x);
    snprintf(x->name, sizeof x->name, "%s", name);
    x->kind = (u8)kind;
    x->w = (u16)w;
    x->h = (u16)h;
    x->psm = (u8)psm;
    x->first = ~0ull;
    slots[slot] = ++nrows;
    return (int)nrows - 1;
}

static int kind_of(const char *s) {
    for (int k = 0; k < 4; k++)
        if (!strcmp(s, KIND[k])) return k;
    return -1;
}

/* Reads an existing file; rows that do not parse are dropped (and counted). */
static void load_locked(void) {
    char path[1200], line[256];
    u32 bad = 0, got = 0;
    file_path(path, sizeof path, 0);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    int first = 1;
    while (fgets(line, sizeof line, f)) {
        char name[96], kind[16];
        unsigned w, h, psm;
        unsigned long long count, ff;
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (first) {
            first = 0;
            const char *b = line;
            if ((u8)b[0] == 0xEF && (u8)b[1] == 0xBB && (u8)b[2] == 0xBF) b += 3;
            if (!strncmp(b, "name,", 5)) continue;
        }
        if (!n) continue;
        if (sscanf(line, "%95[^,],%15[^,],%u,%u,%u,%llu,%llu", name, kind, &w, &h, &psm,
                   &count, &ff) != 7 || kind_of(kind) < 0) {
            bad++;
            continue;
        }
        int r = add_locked(name, kind_of(kind), w, h, psm);
        if (r < 0) { bad++; continue; }
        rows[r].base += count;
        if (ff < rows[r].first) rows[r].first = ff;
        got++;
    }
    fclose(f);
    ps2_log("texseen: read %u names from '%s'%s", got, path,
            bad ? " (some lines did not parse and are dropped)" : "");
}

int ps2_texseen_on(void) {
    if (!ps2_texpack_record()) return 0;
    pthread_mutex_lock(&lock);
    if (!loaded) {
        loaded = 1;
        slots = (u32 *)calloc(SLOTS, sizeof *slots);
        if (slots) load_locked();
        else loaded = -1;
    }
    int r = loaded > 0;
    pthread_mutex_unlock(&lock);
    return r;
}

int ps2_texseen_note(const char *name, int kind, u32 w, u32 h, u32 psm) {
    if (!ps2_texseen_on()) return -1;
    pthread_mutex_lock(&lock);
    u32 before = nrows;
    int r = add_locked(name, kind, w, h, psm);
    if (r >= 0) {
        row *x = &rows[r];
        if (nrows != before) fresh++;
        if (kind == PS2_SEEN_OVERRIDE
            && (x->kind == PS2_SEEN_PCSX2 || x->kind == PS2_SEEN_REGION))
            x->kind = PS2_SEEN_OVERRIDE;
        x->session++;
        if (field_now < x->first) x->first = field_now;
        dirty = 1;
    }
    pthread_mutex_unlock(&lock);
    return r;
}

void ps2_texseen_bump(int r) {
    if (r < 0) return;
    pthread_mutex_lock(&lock);
    if ((u32)r < nrows) { rows[r].session++; dirty = 1; }
    pthread_mutex_unlock(&lock);
}

static int row_cmp(const void *a, const void *b) {
    return strcmp(((const row *)a)->name, ((const row *)b)->name);
}

/* A copy is sorted and written without the lock, to a temporary file that
 * then replaces the old one. */
void ps2_texseen_flush(void) {
    char path[1200], tmp[1200], idx[1100];
    pthread_mutex_lock(&lock);
    if (loaded <= 0 || !dirty || !nrows) { pthread_mutex_unlock(&lock); return; }
    row *copy = (row *)malloc((size_t)nrows * sizeof *rows);
    u32 n = nrows;
    if (copy) { memcpy(copy, rows, (size_t)n * sizeof *rows); dirty = 0; }
    file_path(path, sizeof path, 0);
    file_path(tmp, sizeof tmp, 1);
    snprintf(idx, sizeof idx, "%s/_index", dir);
    pthread_mutex_unlock(&lock);
    if (!copy) return;
    qsort(copy, n, sizeof *copy, row_cmp);
    SDL_CreateDirectory(idx);
    FILE *f = fopen(tmp, "wb");
    int ok = f != NULL;
    if (f) {
        fputs("name,kind,orig_w,orig_h,psm,count,first_field\n", f);
        for (u32 i = 0; i < n; i++)
            fprintf(f, "%s,%s,%u,%u,%u,%llu,%llu\n", copy[i].name, KIND[copy[i].kind & 3u],
                    copy[i].w, copy[i].h, copy[i].psm,
                    (unsigned long long)(copy[i].base + copy[i].session),
                    (unsigned long long)(copy[i].first == ~0ull ? 0ull : copy[i].first));
        ok = !ferror(f);
        ok &= fclose(f) == 0;
    }
    if (ok) ok = SDL_RenamePath(tmp, path);
    if (!ok) {
        ps2_log("texseen: could not write '%s'", path);
        pthread_mutex_lock(&lock);
        dirty = 1;
        pthread_mutex_unlock(&lock);
    }
    free(copy);
}

void ps2_texseen_poll(unsigned long long field) {
    int write = 0;
    pthread_mutex_lock(&lock);
    field_now = field;
    if (loaded > 0 && dirty && field >= written_at + WRITE_EVERY) {
        written_at = field;
        write = 1;
    }
    pthread_mutex_unlock(&lock);
    if (write) ps2_texseen_flush();
}

void ps2_texseen_counts(u32 *r, u32 *f) {
    pthread_mutex_lock(&lock);
    *r = nrows;
    *f = fresh;
    pthread_mutex_unlock(&lock);
}
