/* Texture dumping.  See ps2_texdump.h.
 *
 * A file is named <hash of size and pixels>_<width>x<height>[_cut].png, so the
 * same picture gets the same name in every session: that name is what a
 * replacement would be matched by.  "_cut" marks a region the renderer cut out
 * of a larger texture.  Pixels are written exactly as decoded; alpha keeps the
 * game's own values (on the PS2, 128 usually means opaque), so many images look
 * half transparent in a viewer. */
#include "ps2_texdump.h"
#include "ps2_capture.h"                 /* ps2_mkdir_p */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define MAX_FILES      6000u
#define MAX_BYTES      (400u << 20)
#define SEEN_SLOTS     (1u << 17)      /* (key, version) pairs; a power of 2 */
#define NAME_SLOTS     (1u << 15)      /* content hashes written */
#define KEY_SLOTS      4096u
/* A slot whose contents keep changing is streamed picture data, or a page the
 * game refills piece by piece.  Keep only the first few versions, fewer for
 * big slots. */
#define BIG_PIXELS     32768u
#define LIMIT_BIG      24u
#define LIMIT_SMALL    64u

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int state = -1;                 /* -1 until PS2_TEXTURE_DUMP is read */
static char dir[512];
static int dir_ready;
static u64 *seen, *names;
static u32 nseen, nnames;
static struct { u64 key; u32 count; } keys[KEY_SLOTS];
static ps2_texdump_status st;

static int enabled_locked(void) {
    if (state < 0) {
        const char *e = getenv("PS2_TEXTURE_DUMP");
        state = e && *e && *e != '0';
    }
    return state;
}

void ps2_texdump_set_enabled(int on) {
    pthread_mutex_lock(&lock);
    state = on != 0;
    pthread_mutex_unlock(&lock);
    ps2_log("texdump: %s", on ? "on" : "off");
}

void ps2_texdump_get_status(ps2_texdump_status *out) {
    pthread_mutex_lock(&lock);
    *out = st;
    out->enabled = enabled_locked();
    pthread_mutex_unlock(&lock);
}

static u64 fnv(u64 h, const void *p, size_t n) {
    const u8 *b = (const u8 *)p;
    while (n--) h = (h ^ *b++) * 1099511628211ull;
    return h;
}

/* Open-addressed set of nonzero values.  Returns 1 if it was already there. */
static int set_add(u64 *table, u32 slots, u32 *count, u64 v) {
    if (!v) v = 1;
    u32 i = (u32)((v * 0x9E3779B97F4A7C15ull) >> 40) & (slots - 1u);
    while (table[i]) {
        if (table[i] == v) return 1;
        i = (i + 1u) & (slots - 1u);
    }
    if (*count < slots - slots / 4u) { table[i] = v; (*count)++; }
    return 0;
}

/* ---- PNG ------------------------------------------------------------------ */

static void be32(u8 *p, u32 v) {
    p[0] = (u8)(v >> 24); p[1] = (u8)(v >> 16); p[2] = (u8)(v >> 8); p[3] = (u8)v;
}

static int chunk(FILE *f, const char *type, const u8 *data, u32 n) {
    u8 head[8], tail[4];
    be32(head, n);
    memcpy(head + 4, type, 4);
    uLong c = crc32(crc32(0, NULL, 0), head + 4, 4);
    if (n) c = crc32(c, data, n);
    be32(tail, (u32)c);
    return fwrite(head, 1, 8, f) == 8 && (!n || fwrite(data, 1, n, f) == n)
        && fwrite(tail, 1, 4, f) == 4;
}

/* Compression is the fastest level: this runs while the game is drawing. */
static int write_png(const char *path, const u8 *rgba, u32 w, u32 h, u32 *size) {
    size_t row = (size_t)w * 4u + 1u, raw = row * h;
    uLongf zlen = compressBound((uLong)raw);
    u8 *plain = (u8 *)malloc(raw), *z = (u8 *)malloc(zlen);
    int ok = 0;
    if (plain && z) {
        for (u32 y = 0; y < h; y++) {
            plain[y * row] = 0;                       /* no row filter */
            memcpy(plain + y * row + 1, rgba + (size_t)y * w * 4u, (size_t)w * 4u);
        }
        u8 ihdr[13];
        be32(ihdr, w); be32(ihdr + 4, h);
        ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = ihdr[11] = ihdr[12] = 0;
        FILE *f = compress2(z, &zlen, plain, (uLong)raw, 1) == Z_OK
                      ? fopen(path, "wb") : NULL;
        if (f) {
            static const u8 sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
            ok = fwrite(sig, 1, 8, f) == 8 && chunk(f, "IHDR", ihdr, 13)
              && chunk(f, "IDAT", z, (u32)zlen) && chunk(f, "IEND", NULL, 0);
            if (fclose(f)) ok = 0;
            if (!ok) remove(path);
            *size = (u32)(zlen + 57u);
        }
    }
    free(plain);
    free(z);
    return ok;
}

/* ---- offering ------------------------------------------------------------- */

void ps2_texdump_offer(u64 key, u32 version, const u8 *rgba, u32 w, u32 h) {
    if (state == 0) return;                     /* the common, cheap case */
    pthread_mutex_lock(&lock);
    if (!enabled_locked() || st.full || !rgba || !w || !h || w > 4096u || h > 4096u)
        goto out;
    if (!seen) seen = (u64 *)calloc(SEEN_SLOTS, sizeof *seen);
    if (!names) names = (u64 *)calloc(NAME_SLOTS, sizeof *names);
    if (!seen || !names) goto out;
    {
        u64 pair = fnv(fnv(fnv(1469598103934665603ull, &key, sizeof key),
                           &version, sizeof version), &w, sizeof w) ^ h;
        if (set_add(seen, SEEN_SLOTS, &nseen, pair)) goto out;
    }
    {
        u32 i = (u32)((key * 0x9E3779B97F4A7C15ull) >> 52) & (KEY_SLOTS - 1u);
        if (keys[i].key != key) { keys[i].key = key; keys[i].count = 0; }
        u32 limit = w * h >= BIG_PIXELS ? LIMIT_BIG : LIMIT_SMALL;
        if (++keys[i].count > limit) { st.skipped_busy++; goto out; }
    }
    {
        u64 id = fnv(fnv(fnv(1469598103934665603ull, &w, sizeof w), &h, sizeof h),
                     rgba, (size_t)w * h * 4u);
        if (set_add(names, NAME_SLOTS, &nnames, id)) goto out;
        if (!dir_ready) {
            const char *e = getenv("PS2_TEXTURE_DUMP_DIR");
            snprintf(dir, sizeof dir, "%s", e && *e ? e : "texture_dumps");
            ps2_mkdir_p(dir);
            dir_ready = 1;
            ps2_log("texdump: writing to '%s'", dir);
        }
        char path[640];
        snprintf(path, sizeof path, "%s/%016llx_%ux%u%s.png", dir,
                 (unsigned long long)id, w, h, key >> 63 ? "_cut" : "");
        FILE *have = fopen(path, "rb");          /* from an earlier session */
        if (have) { fclose(have); goto out; }
        u32 size = 0;
        if (!write_png(path, rgba, w, h, &size)) {
            ps2_log("texdump: could not write '%s'; stopping", path);
            st.full = 1;
            goto out;
        }
        st.saved++;
        st.bytes += size;
        if (st.saved >= MAX_FILES || st.bytes >= MAX_BYTES) {
            st.full = 1;
            ps2_log("texdump: session limit reached (%u files, %.0f MB)",
                    st.saved, (double)st.bytes / 1048576.0);
        }
    }
out:
    pthread_mutex_unlock(&lock);
}
