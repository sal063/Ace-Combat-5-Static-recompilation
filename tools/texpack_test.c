/* Texture pack registry, priority.txt, pack.toml, per-file alpha, and the
 * seen-texture index, on made-up packs in out/texpack_test.  Built and run by
 * tools/test_texpacks.py; needs no game files. */
#include "ps2_runtime.h"
#include "ps2_settings.h"
#include "ps2_texrep.h"
#include "ps2_texhd.h"
#include "ps2_texseen.h"
#include <SDL3/SDL.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

u8 *ps2_pt[PS2_PT_ENTRIES];
u8 *ps2_ram;
u8 *ps2_spr;
void ps2_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}
u8   ps2_mmio_r8(u32 a) { (void)a; abort(); }
u16  ps2_mmio_r16(u32 a) { (void)a; abort(); }
u32  ps2_mmio_r32(u32 a) { (void)a; abort(); }
u64  ps2_mmio_r64(u32 a) { (void)a; abort(); }
void ps2_mmio_r128(ps2_reg128 *d, u32 a) { (void)d; (void)a; abort(); }
void ps2_mmio_w8(u32 a, u8 v) { (void)a; (void)v; abort(); }
void ps2_mmio_w16(u32 a, u16 v) { (void)a; (void)v; abort(); }
void ps2_mmio_w32(u32 a, u32 v) { (void)a; (void)v; abort(); }
void ps2_mmio_w64(u32 a, u64 v) { (void)a; (void)v; abort(); }
void ps2_mmio_w128(u32 a, const ps2_reg128 *v) { (void)a; (void)v; abort(); }
unsigned char *ps2_wic_load(const char *path, unsigned *w, unsigned *h) {
    (void)path; *w = *h = 0; return NULL;
}

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static char root[512];

/* getenv reads the C library's copy of the environment. */
static void set_env(const char *k, const char *v) {
#ifdef _WIN32
    _putenv_s(k, v);
#else
    setenv(k, v, 1);
#endif
}

/* A w x h PNG whose alpha is `a` everywhere, with `edge` texels of alpha
 * `edge_a` along the first row. */
static void png(const char *rel, int w, int h, int a, int edge, int edge_a) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", path);
    *strrchr(dir, '/') = 0;
    SDL_CreateDirectory(dir);
    SDL_Surface *s = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
    u8 *p = (u8 *)s->pixels;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            u8 *q = p + y * s->pitch + x * 4;
            q[0] = 200; q[1] = 100; q[2] = 50;
            q[3] = (u8)(y == 0 && x < edge ? edge_a : a);
        }
    if (!SDL_SavePNG(s, path)) printf("could not write %s: %s\n", path, SDL_GetError());
    SDL_DestroySurface(s);
}

static void text(const char *rel, const char *body) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s", root, rel);
    FILE *f = fopen(path, "wb");
    fputs(body, f);
    fclose(f);
}

static const ps2_texpack_info *find(const ps2_texpack_info *v, u32 n, const char *name) {
    for (u32 i = 0; i < n; i++)
        if (!strcmp(v[i].name, name)) return &v[i];
    return NULL;
}

/* Polls until the background read has been swapped in. */
static int settle(void) {
    for (int i = 0; i < 400; i++) {
        if (ps2_texrep_poll(1000u + (unsigned)i) && !ps2_texpack_busy()) return 1;
        SDL_Delay(10);
    }
    return 0;
}

static ps2_texrep_name name_of(u64 tex, u64 clut, u32 bits, u32 rw, u32 rh) {
    ps2_texrep_name n;
    memset(&n, 0, sizeof n);
    n.tex_hash = tex;
    n.clut_hash = clut;
    n.has_clut = 1;
    n.bits = bits;
    n.region_w = rw;
    n.region_h = rh;
    return n;
}

int main(int argc, char **argv) {
    static ps2_texpack_info v[PS2_TEXPACK_MAX];
    if (argc < 2) return 2;
    snprintf(root, sizeof root, "%s", argv[1]);
    SDL_CreateDirectory(root);
    /* bits: T8 (0x13), 16 x 16 */
    const u32 bits = 0x13u | (4u << 6) | (4u << 10);
    png("packA/aaaa-1111-00001113.png", 16, 16, 128, 0, 0);      /* same size, PS2 alpha */
    png("packA/bbbb-2222-00001113.png", 32, 32, 128, 0, 0);      /* 2x */
    png("packA/cccc-3333-00001113.png", 24, 24, 128, 0, 0);      /* not whole */
    png("packA/dddd-4444-00001113.png", 8, 8, 128, 0, 0);        /* smaller */
    png("packA/eeee-5555-r8x4-00001113.png", 16, 8, 128, 0, 0);  /* region, 2x */
    png("packA/sub/ffff-6666-00001113.png", 64, 32, 128, 0, 0);  /* 4x by 2x */
    png("packA/notaname.png", 4, 4, 128, 0, 0);
    text("packA/readme.txt", "x");
    text("packA/pack.toml",
         "# test\nname = \"Pack A\"\nauthor = 'someone'\nversion = \"1.2\"\n"
         "licence_note = \"see readme\"\nnote = \"a note\"\nalpha_convention = \"pcsx2-128\"\n"
         "priority = 5\nbogus = 1\n[alpha_files]\n\"bbbb-2222-00001113\" = \"full-255\"\n");
    /* Same-size button-like files: full alpha found from the pixels. */
    png("buttons/1234-abcd-00001113.png", 16, 16, 255, 12, 200);
    png("buttons/5678-abcd-00001113.png", 16, 16, 0, 16, 128);   /* PS2 alpha */
    png("buttons/aaaa-1111-00001113.png", 16, 16, 255, 0, 0);    /* duplicate of packA's */
    png("ground/terrain/m1/0123456789ABCDEF.png", 256, 256, 255, 0, 0);
    png("_hidden/9999-1111-00001113.png", 16, 16, 128, 0, 0);
    png(".dot/9999-2222-00001113.png", 16, 16, 128, 0, 0);
    png("loose/../9999-3333-00001113.png", 16, 16, 128, 0, 0);
    text("priority.txt", "# my order\nground\n-buttons\n");

    char csvdir[600], csv[700];
    snprintf(csvdir, sizeof csvdir, "%s/_index", root);
    SDL_CreateDirectory(csvdir);
    snprintf(csv, sizeof csv, "%s/_index/" "SLUS-21346_seen.csv", root);
    text("_index/SLUS-21346_seen.csv",
         "name,kind,orig_w,orig_h,psm,count,first_field\naaaa-1111-00001113,pcsx2,16,16,19,5,7\n"
         "zzzz-1-00001113,region,8,8,19,2,3\nbroken line\n");

    set_env("PS2_TEXREP_DIR", root);
    set_env("PS2_TEXREP_RECORD", "1");
    set_env("PS2_TEXREP_SYNC", "1");
    ps2_settings_defaults(&ps2_cfg);
    ps2_texrep_poll(500);                 /* the field this "session" starts at */
    CHECK(ps2_texrep_wanted(), "nothing wanted");
    CHECK(ps2_texpack_busy(), "file sizes are not read in the background");
    CHECK(settle(), "the background read with file sizes never came");

    u32 n = ps2_texpack_list(v, PS2_TEXPACK_MAX);
    printf("%u packs:", n);
    for (u32 i = 0; i < n; i++) printf(" '%s'%s", v[i].name, v[i].enabled ? "" : "(off)");
    printf("\n");
    CHECK(n == 4, "expected 4 packs (packA, buttons, ground, loose files), got %u", n);
    CHECK(!find(v, n, "_hidden") && !find(v, n, ".dot"), "a '_' or '.' folder became a pack");
    CHECK(n >= 3 && !strcmp(v[0].name, "ground") && !strcmp(v[1].name, "buttons"),
          "priority.txt order not kept");
    const ps2_texpack_info *a = find(v, n, "packA"), *b = find(v, n, "buttons");
    const ps2_texpack_info *g = find(v, n, "ground"), *l = find(v, n, "");
    CHECK(a && a->enabled && b && !b->enabled && g && g->enabled, "switches wrong");
    CHECK(l && !l->movable, "loose files missing or movable");
    if (a) {
        printf("packA: files %u png %u other %u pcsx2 %u region %u invalid %u overrides %u; "
               "hist %u %u %u %u %u smaller %u aspect %u; meta '%s' '%s' '%s' '%s' '%s' "
               "prio %d problems %d; scheme '%s'\n", a->files, a->png, a->other, a->pcsx2,
               a->region, a->invalid, a->overrides, a->files_q.hist[0], a->files_q.hist[1],
               a->files_q.hist[2], a->files_q.hist[3], a->files_q.hist[4], a->files_q.smaller,
               a->files_q.aspect, a->title, a->author, a->version, a->licence, a->notes,
               a->priority_hint, a->meta_problems, a->scheme);
        CHECK(a->files == 9 && a->png == 7 && a->other == 2, "packA file counts");
        CHECK(a->pcsx2 == 6 && a->region == 1 && a->invalid == 1 && a->overrides == 1,
              "packA name counts");
        CHECK(a->files_q.hist[PS2_TEXPACK_1X] == 1 && a->files_q.hist[PS2_TEXPACK_2X] == 2
              && a->files_q.hist[PS2_TEXPACK_NON_INT] == 2 && a->files_q.smaller == 1
              && a->files_q.aspect == 1, "packA size histogram");
        CHECK(!strcmp(a->title, "Pack A") && !strcmp(a->author, "someone")
              && !strcmp(a->licence, "see readme") && !strcmp(a->notes, "a note")
              && a->priority_hint == 5 && a->meta_problems == 1 && !a->full_alpha,
              "pack.toml keys and aliases");
    }
    if (g) CHECK(g->terrain == 1 && !strcmp(g->scheme, "terrain tiles"), "ground scheme '%s'",
                 g->scheme);
    if (b) CHECK(b->overrides == 3, "buttons same-size count %u", b->overrides);

    /* Lookups: packA's file wins aaaa (buttons off); seen index rows. */
    int seen = -2;
    ps2_texrep_name nm = name_of(0xaaaa, 0x1111, bits, 0, 0);
    int id = ps2_texrep_lookup(&nm, 16, 16, &seen);
    CHECK(id >= 0 && ps2_texrep_same_size(id, 16, 16), "aaaa not found same size");
    CHECK(seen >= 0, "no seen row");
    u8 px[16 * 16 * 4];
    memset(px, 77, sizeof px);
    CHECK(ps2_texrep_apply_same(id, 16, 16, px, 16, 16) && px[3] == 255,
          "PS2 alpha 128 did not become 255 (%u)", px[3]);
    nm = name_of(0xeeee, 0x5555, bits, 8, 4);
    CHECK(ps2_texrep_lookup(&nm, 8, 4, &seen) >= 0, "region name not found");
    nm = name_of(0x7777, 0x1, bits, 0, 0);
    CHECK(ps2_texrep_lookup(&nm, 16, 16, &seen) < 0 && seen >= 0, "a miss is not recorded");
    nm = name_of(0x9999, 0x1111, bits, 0, 0);
    CHECK(ps2_texrep_lookup(&nm, 16, 16, NULL) < 0, "a file in _hidden was used");

    /* Switch buttons on, move it first: priority.txt and the swap. */
    CHECK(ps2_texpack_set_enabled("buttons", 1), "could not switch buttons on");
    CHECK(settle(), "the new index never came");
    CHECK(ps2_texpack_move("buttons", -1), "could not move buttons up");
    CHECK(settle(), "the new index never came after the move");
    n = ps2_texpack_list(v, PS2_TEXPACK_MAX);
    CHECK(n >= 2 && !strcmp(v[0].name, "buttons") && v[0].enabled, "buttons not first and on");
    {
        char path[700], buf[512] = "";
        snprintf(path, sizeof path, "%s/priority.txt", root);
        FILE *f = fopen(path, "rb");
        size_t got = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
        if (f) fclose(f);
        buf[got] = 0;
        printf("priority.txt now:\n%s", buf);
        CHECK(strstr(buf, "# my order\n") && strstr(buf, "buttons\nground\npackA\n"),
              "priority.txt not as expected");
    }
    nm = name_of(0x1234, 0xabcd, bits, 0, 0);
    id = ps2_texrep_lookup(&nm, 16, 16, &seen);
    memset(px, 77, sizeof px);
    CHECK(id >= 0 && ps2_texrep_apply_same(id, 16, 16, px, 16, 16)
          && px[3] == 200 && px[12 * 4 + 3] == 255,
          "full-alpha button edge changed (%u, %u)", px[3], px[12 * 4 + 3]);
    nm = name_of(0x5678, 0xabcd, bits, 0, 0);
    id = ps2_texrep_lookup(&nm, 16, 16, &seen);
    memset(px, 77, sizeof px);
    CHECK(id >= 0 && ps2_texrep_apply_same(id, 16, 16, px, 16, 16)
          && px[3] == 255 && px[16 * 4 + 3] == 0, "PS2-alpha file (%u, %u)", px[3],
          px[16 * 4 + 3]);
    nm = name_of(0xaaaa, 0x1111, bits, 0, 0);
    id = ps2_texrep_lookup(&nm, 16, 16, &seen);
    memset(px, 77, sizeof px);
    CHECK(id >= 0 && ps2_texrep_apply_same(id, 16, 16, px, 16, 16) && px[0] == 200,
          "buttons' aaaa does not win after the move");

    /* Change a file, add one, remove one: the rescan sees it. */
    {
        char path[700];
        snprintf(path, sizeof path, "%s/packA/notaname.png", root);
        remove(path);
        SDL_Delay(1100);
        png("packA/cccc-3333-00001113.png", 32, 32, 128, 0, 0);
        png("packA/new0-1-00001113.png", 16, 16, 128, 0, 0);
        ps2_texpack_rescan();
        CHECK(settle(), "the rescan never came");
        n = ps2_texpack_list(v, PS2_TEXPACK_MAX);
        a = find(v, n, "packA");
        CHECK(a && a->added == 1 && a->removed == 1 && a->changed == 1,
              "rescan changes %u %u %u", a ? a->added : 0, a ? a->removed : 0,
              a ? a->changed : 0);
    }
    /* Everything off. */
    CHECK(ps2_texpack_set_enabled("buttons", 0) && settle(), "buttons off");
    CHECK(ps2_texpack_set_enabled("packA", 0) && settle(), "packA off");
    CHECK(ps2_texpack_set_enabled("ground", 0) && settle(), "ground off");
    nm = name_of(0xbbbb, 0x2222, bits, 0, 0);
    CHECK(ps2_texrep_lookup(&nm, 16, 16, &seen) < 0, "a file of a pack switched off was used");

    ps2_texrep_report();
    {
        FILE *f = fopen(csv, "rb");
        char line[256];
        int rows = 0, head = 0, aaaa = 0, dup = 0, ok_count = 0;
        char names[64][96];
        while (f && fgets(line, sizeof line, f)) {
            if (!strncmp(line, "name,kind,orig_w,orig_h,psm,count,first_field", 45)) { head++; continue; }
            char nmx[96]; unsigned long long c, ff; unsigned w, h, p; char kind[16];
            if (sscanf(line, "%95[^,],%15[^,],%u,%u,%u,%llu,%llu", nmx, kind, &w, &h, &p, &c, &ff) != 7) continue;
            for (int i = 0; i < rows && i < 64; i++) dup += !strcmp(names[i], nmx);
            if (rows < 64) snprintf(names[rows], 96, "%s", nmx);
            rows++;
            if (!strcmp(nmx, "aaaa-1111-00001113")) {
                aaaa = 1;
                ok_count = c >= 7 && ff == 7 && !strcmp(kind, "override");
                printf("aaaa row: %s", line);
            }
        }
        if (f) fclose(f);
        printf("seen csv: %d rows, header %d\n", rows, head);
        CHECK(head == 1 && rows >= 6 && aaaa && ok_count && !dup,
              "seen index (rows %d, header %d, aaaa %d, counts %d, duplicates %d)", rows,
              head, aaaa, ok_count, dup);
    }
    printf("texpack test: %s\n", fails ? "FAILED" : "all checks passed");
    return fails ? 1 : 0;
}
