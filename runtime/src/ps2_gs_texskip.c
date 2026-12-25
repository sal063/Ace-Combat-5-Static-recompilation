/* The texture decode skip: input hashing and the table of last results.  See
 * ps2_gs_texskip.h. */
#include "ps2_gs_texskip.h"
#include "ps2_settings.h"
#include "ps2_texrep.h"
#include "ps2_vk.h"
#include <SDL3/SDL_timer.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
__declspec(dllimport) int __stdcall QueryThreadCycleTime(void *, unsigned long long *);
__declspec(dllimport) void *__stdcall GetCurrentThread(void);
static u64 thread_cycles(void) {
    unsigned long long c = 0;
    QueryThreadCycleTime(GetCurrentThread(), &c);
    return c;
}
#else
static u64 thread_cycles(void) { return SDL_GetTicksNS(); }
#endif

#define TSK_N 8192u
typedef struct {
    u64 t0, clut, in, pal, key, out;
    u32 lod, hash, index, w, h;
    u8 used;
} tsk_entry;

static tsk_entry tsk_tab[TSK_N];
static struct {
    u64 decodes, skipped, texels_skipped, kept_same_size, probe, loop;
    u64 compared, bad_pixels, bad_version, bad_index;
    u64 ctl_compared, ctl_bad;
} tsk;

/* Hash exactly what the decode reads, before it runs: format, base, buffer
 * width, size, the expanded palette (indexed formats) or TEXA (others), and
 * every 256-byte block under the w x h window, each through the page redirect.
 * Fails if a block lies outside video memory. */
static int hash_input(const ps2_texskip_input *in, u64 *all, u64 *pal) {
    static u8 *raw;
    u64 head[8];
    size_t n = 0;
    const gs_geom *g = in->g;
    const u32 tw = in->tw, th = in->th;
    if (!tw || !th || tw > 1024u || th > 1024u) return 0;
    if (!raw) raw = (u8 *)malloc(((size_t)1024u * 1024u + 4096u) * 4u);
    if (!raw) return 0;
    u32 ppr = in->tbw / g->pw;
    if (!ppr) ppr = 1;
    for (u32 y = 0; y < th; y += g->bh)
        for (u32 x = 0; x < tw; x += g->bw) {
            const u32 page = (y >> g->phsh) * ppr + (x >> g->pwsh);
            const u32 block = g->tab[((y & g->phmask) >> g->bhsh) * g->tabcols
                                     + ((x & g->pwmask) >> g->bwsh)];
            const u64 bit = (u64)in->tbp * 8u + (u64)page * 65536u
                            + (u64)block * 2048u;
            const u64 at = bit >> 3;
            const u8 *src = in->vram;
            if (at + 256u > in->vram_size) return 0;
            if (in->page_base) {
                const u32 pg = (u32)(bit >> 16);
                src = pg < in->pages ? in->page_base[pg] : in->vram;
            }
            if (n + 256u > (size_t)1024u * 1024u * 4u) return 0;
            memcpy(raw + n, src + at, 256u);
            n += 256u;
        }
    const u64 blocks = ps2_texrep_hash(raw, n);
    *pal = in->pal ? ps2_texrep_hash(in->pal, 256u * 4u) : in->texa;
    head[0] = in->psm; head[1] = in->tbp; head[2] = in->tbw;
    head[3] = tw; head[4] = th;
    head[5] = blocks; head[6] = *pal; head[7] = (u64)(in->pal != NULL);
    *all = ps2_texrep_hash(head, sizeof head);
    return 1;
}

/* The table is only kept up while the skip is on, so it is emptied at each
 * change: after a switch each identity is decoded once before it can be
 * skipped, as at the start. */
int ps2_texskip_mode(void) {
    static int env = -1, last = PS2_TEXSKIP_OFF;
    int v;
    if (env < 0) {
        const char *e = getenv("PS2_TEX_SKIP");
        env = e && !strcmp(e, "check") ? PS2_TEXSKIP_CHECK : PS2_TEXSKIP_ON;
    }
    v = ps2_trial(PS2_X_TEXSKIP) ? env : PS2_TEXSKIP_OFF;
    if (v != last) {
        ps2_texskip_reset();
        last = v;
        if (v == PS2_TEXSKIP_CHECK)
            ps2_log("texskip: check mode, decoding everything");
    }
    return v;
}

void ps2_texskip_reset(void) { memset(tsk_tab, 0, sizeof tsk_tab); }

static tsk_entry *slot_of(u64 t0, u64 clut, u32 lod) {
    u32 s = (u32)(((t0 * 0x9E3779B97F4A7C15ull) ^ (clut * 0xC2B2AE3D27D4EB4Full)
                   ^ (u64)lod * 0x165667B19E3779F9ull) >> 40) & (TSK_N - 1u);
    return &tsk_tab[s];
}

int ps2_texskip_lookup(ps2_texskip_decode *d, const ps2_texskip_input *in,
                       u64 t0, u64 clut, u32 lod) {
    const u64 began = thread_cycles();
    d->ok = hash_input(in, &d->in, &d->pal);
    tsk.probe += thread_cycles() - began;
    tsk.decodes++;
    tsk_entry *e = slot_of(t0, clut, lod);
    d->entry = e;
    d->t0 = t0; d->clut = clut; d->lod = lod; d->w = in->tw; d->h = in->th;
    if (d->ok && e->used && e->t0 == t0 && e->clut == clut && e->lod == lod
        && e->w == d->w && e->h == d->h) {
        d->would = e->in == d->in
                   && ps2_vk_texture_is(e->index, e->key, e->hash);
        d->would_wrong = e->pal == d->pal;
    }
    return d->would && d->mode == PS2_TEXSKIP_ON;
}

void ps2_texskip_take(ps2_texskip_decode *d, int needs_pixels) {
    if (needs_pixels) {
        tsk.kept_same_size++;
        return;
    }
    d->skipped = 1;
    tsk.skipped++;
    tsk.texels_skipped += (u64)d->w * d->h;
}

void ps2_texskip_loop_begin(ps2_texskip_decode *d) {
    d->began = thread_cycles();
}

void ps2_texskip_loop_end(ps2_texskip_decode *d) {
    tsk.loop += thread_cycles() - d->began;
}

void ps2_texskip_compare(ps2_texskip_decode *d, const u8 *pixels, u32 bytes,
                         u64 key, u32 hash, int same_size_rep) {
    const tsk_entry *e = (const tsk_entry *)d->entry;
    if (d->mode != PS2_TEXSKIP_CHECK || !d->ok) return;
    d->out = ps2_texrep_hash(pixels, bytes);
    if (d->would && !same_size_rep) {
        const u8 *held = ps2_vk_texture_pixels(e->index);
        tsk.compared++;
        if (key != e->key || hash != e->hash) tsk.bad_version++;
        if (!held || memcmp(held, pixels, bytes)) tsk.bad_pixels++;
    }
    if (d->would_wrong && !same_size_rep) {
        tsk.ctl_compared++;
        if (d->out != e->out) tsk.ctl_bad++;
    }
}

void ps2_texskip_held(const ps2_texskip_decode *d, u32 *index, u32 *hash) {
    const tsk_entry *e = (const tsk_entry *)d->entry;
    *index = e->index;
    *hash = e->hash;
}

void ps2_texskip_store(ps2_texskip_decode *d, u32 index, u64 key, u32 hash,
                       int same_size_rep) {
    tsk_entry *e = (tsk_entry *)d->entry;
    if (!d->mode || d->skipped) return;
    if (d->mode == PS2_TEXSKIP_CHECK && d->would && !same_size_rep
        && index != e->index)
        tsk.bad_index++;
    /* A result holding a same-size replacement is never reused. */
    e->used = d->ok && !same_size_rep && index != 0xFFFFFFFFu;
    e->t0 = d->t0; e->clut = d->clut; e->lod = d->lod; e->w = d->w; e->h = d->h;
    e->in = d->in; e->pal = d->pal; e->out = d->out;
    e->key = key; e->hash = hash; e->index = index;
}

void ps2_texskip_report(void) {
    if (!tsk.decodes) return;
    ps2_log("texskip: %llu decodes, %llu pixel loops skipped (%llu texels); "
            "%llu equal inputs decoded for a same-size replacement; input hash "
            "%.0f Mcyc, pixel loops run %.0f Mcyc",
            (unsigned long long)tsk.decodes, (unsigned long long)tsk.skipped,
            (unsigned long long)tsk.texels_skipped,
            (unsigned long long)tsk.kept_same_size, tsk.probe / 1e6,
            tsk.loop / 1e6);
    if (ps2_texskip_mode() != PS2_TEXSKIP_CHECK) return;
    ps2_log("texskip check: %llu would-be skips compared: %llu pixel "
            "mismatches, %llu version mismatches, %llu index mismatches",
            (unsigned long long)tsk.compared,
            (unsigned long long)tsk.bad_pixels,
            (unsigned long long)tsk.bad_version,
            (unsigned long long)tsk.bad_index);
    ps2_log("texskip negative control (texel blocks ignored): %llu accepted by "
            "the wrong test, %llu of them mismatched%s",
            (unsigned long long)tsk.ctl_compared,
            (unsigned long long)tsk.ctl_bad,
            tsk.ctl_bad ? " (as it should)" : "  <-- THE CHECK CAUGHT NOTHING");
}
