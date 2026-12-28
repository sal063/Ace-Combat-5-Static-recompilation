#include "ps2_runtime.h"
#include "ps2_settings.h"
#include <SDL3/SDL.h>
#include <math.h>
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

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

static int feq(float a, float b) { return fabsf(a - b) < 1e-5f; }

static float game_axis(u8 b) {
    const int c = PS2_PAD_GAME_CENTRE;   /* as the game's pad code reads a byte */
    if (b < 128 - c) return (float)(128 - c - b) / (float)(128 - c);
    if (b > 128 + c) return fminf((float)(b - 128 - c) / (float)(128 - c), 1.0f);
    return 0.0f;
}

static void our_stick(float dz, float scale, int diagonal, int invert, int x, int y, u8 *ox, u8 *oy) {
    const float v[4] = { ps2_pad_axis_value(y, 0), ps2_pad_axis_value(y, 1),
                         ps2_pad_axis_value(x, 0), ps2_pad_axis_value(x, 1) };
    ps2_pad_stick(dz, scale, diagonal, invert, v, NULL, ox, oy);
}

/* Every controller action from every state they can reach. */
typedef struct {
    int layout, has;
    int pad[PS2_ACT_COUNT][PS2_BIND_SLOTS], custom[PS2_ACT_COUNT][PS2_BIND_SLOTS];
} pad_state;

#define WALK_MAX 40000

enum { PICK_CLASSIC, PICK_MODERN, PICK_CUSTOM, COPY, RESET_PAD, RESET_ALL, CLEAR_ALL, RELOAD, BIND };

static int classic_rows[PS2_ACT_COUNT][PS2_BIND_SLOTS], modern_rows[PS2_ACT_COUNT][PS2_BIND_SLOTS];

static void walk_get(pad_state *o, const ps2_settings *s) {
    memset(o, 0, sizeof *o);
    o->layout = s->pad_layout;
    o->has = ps2_settings_has_custom_pad(s);
    memcpy(o->pad, s->pad, sizeof o->pad);
    /* the Custom set: on screen under Custom, put away otherwise */
    if (o->has)
        memcpy(o->custom, s->pad_layout == PS2_LAYOUT_CUSTOM ? s->pad : s->pad_custom, sizeof o->custom);
}

static void walk_put(ps2_settings *s, const pad_state *o) {
    ps2_settings_defaults(s);
    s->pad_layout = o->layout;
    s->pad_custom_saved = o->has;
    memcpy(s->pad, o->pad, sizeof s->pad);
    memcpy(s->pad_custom, o->custom, sizeof s->pad_custom);
}

static void walk_rows(void) {
    static const int swaps[3][2] = { { PS2_ACT_L1, PS2_ACT_L2 }, { PS2_ACT_R1, PS2_ACT_R2 },
                                     { PS2_ACT_SQUARE, PS2_ACT_SELECT } };
    ps2_settings s;
    ps2_settings_defaults(&s);
    memcpy(classic_rows, s.pad, sizeof classic_rows);
    memcpy(modern_rows, s.pad, sizeof modern_rows);
    for (int i = 0; i < 3; i++) {
        memcpy(modern_rows[swaps[i][0]], classic_rows[swaps[i][1]], sizeof modern_rows[0]);
        memcpy(modern_rows[swaps[i][1]], classic_rows[swaps[i][0]], sizeof modern_rows[0]);
    }
}

/* Does one action and checks it against the rules.  1 if it kept them. */
static int walk_step(const pad_state *from, pad_state *to, int op, int act, int slot, int code) {
    const int custom_on = from->layout == PS2_LAYOUT_CUSTOM;
    ps2_settings s;
    int ok = 1;
    walk_put(&s, from);
    if (op <= PICK_CUSTOM) ps2_settings_set_pad_layout(&s, op);
    else if (op == COPY) ps2_settings_copy_to_custom_pad(&s);
    else if (op == RESET_PAD) ps2_settings_reset_pad(&s);
    else if (op == RESET_ALL) ps2_settings_reset_all(&s);
    else if (op == CLEAR_ALL) {
        for (int a = 0; a < PS2_ACT_COUNT; a++)
            for (int k = 0; k < PS2_BIND_SLOTS; k++) ps2_settings_bind_pad(&s, a, k, 0);
    } else if (op == RELOAD) {
        walk_put(&ps2_cfg, from);
        ps2_settings_save();
        ps2_settings_load();
        s = ps2_cfg;
    } else ps2_settings_bind_pad(&s, act, slot, code);
    walk_get(to, &s);

    const int locked = !custom_on && from->has;
    const int same_custom = to->has == from->has && !memcmp(to->custom, from->custom, sizeof to->custom);
    if (op == PICK_CLASSIC || op == PICK_MODERN)
        ok = to->layout == op && same_custom
             && !memcmp(to->pad, op == PICK_MODERN ? modern_rows : classic_rows, sizeof to->pad);
    else if (op == PICK_CUSTOM)
        ok = to->layout == PS2_LAYOUT_CUSTOM
             && !memcmp(to->pad, from->has ? from->custom : from->pad, sizeof to->pad);
    else if (op == COPY)
        ok = to->layout == PS2_LAYOUT_CUSTOM && !memcmp(to->pad, from->pad, sizeof to->pad);
    else if (op == RESET_PAD)
        ok = same_custom && !memcmp(to->pad, from->layout == PS2_LAYOUT_MODERN ? modern_rows : classic_rows,
                                    sizeof to->pad);
    else if (op == RESET_ALL)
        ok = same_custom && to->layout == PS2_LAYOUT_CLASSIC
             && !memcmp(to->pad, classic_rows, sizeof to->pad);
    else if (op == RELOAD)
        ok = !memcmp(to, from, sizeof *to);
    else if (op == CLEAR_ALL) {
        static const int none[PS2_ACT_COUNT][PS2_BIND_SLOTS];
        if (locked) ok = !memcmp(to, from, sizeof *to);
        else ok = !memcmp(to->pad, none, sizeof none);
    } else if (locked || from->pad[act][slot] == code)
        ok = !memcmp(to, from, sizeof *to);     /* locked, or nothing to do */
    else {
        for (int r = 0; r < PS2_ACT_COUNT; r++)
            for (int k = 0; k < PS2_BIND_SLOTS; k++) {
                int want = from->pad[r][k];
                if (r == act && k == slot) want = code;
                else if (code && want == code) want = 0;
                if (to->pad[r][k] != want) ok = 0;
            }
        if (to->layout != PS2_LAYOUT_CUSTOM) ok = 0;
    }
    /* one button never drives two rows */
    for (int x = 0; x < PS2_ACT_COUNT * PS2_BIND_SLOTS; x++)
        for (int y = x + 1; y < PS2_ACT_COUNT * PS2_BIND_SLOTS; y++)
            if ((&to->pad[0][0])[x] && (&to->pad[0][0])[x] == (&to->pad[0][0])[y]) ok = 0;
    if (!ok)
        printf("walk: action %d (row %d slot %d button %d) from layout %d saved %d gave layout %d\n",
               op, act, slot, code, from->layout, from->has, to->layout);
    return ok;
}

static int walk_pad_layouts(void) {
    static pad_state seen[WALK_MAX];
    static const int acts[3] = { PS2_ACT_L1, PS2_ACT_L2, PS2_ACT_TRIANGLE };
    const int codes[3] = { PS2_PADBIND_BUTTON(3), PS2_PADBIND_BUTTON(9), 0 };
    ps2_settings s;
    walk_rows();
    ps2_settings_defaults(&s);
    const int actions = BIND + 3 * PS2_BIND_SLOTS * 3;
    int count = 1, steps = 0;
    walk_get(&seen[0], &s);
    for (int at = 0; at < count; at++) {
        for (int op = 0; op < actions; op++) {
            const pad_state from = seen[at];
            pad_state to;
            int act = 0, slot = 0, code = 0;
            if (op == COPY && from.layout == PS2_LAYOUT_CUSTOM) continue;   /* button not shown */
            if (op >= BIND) {
                const int n = op - BIND;
                act = acts[n / (PS2_BIND_SLOTS * 3)];
                slot = n / 3 % PS2_BIND_SLOTS;
                code = codes[n % 3];
            }
            if (!walk_step(&from, &to, op > BIND ? BIND : op, act, slot, code)) return 0;
            steps++;
            int known = 0;
            for (int n = 0; n < count && !known; n++) known = !memcmp(&seen[n], &to, sizeof to);
            if (!known) {
                if (count == WALK_MAX) { printf("walk: too many states\n"); return 0; }
                seen[count++] = to;
            }
        }
    }
    printf("walk: %d controller states, %d actions checked\n", count, steps);
    return 1;
}

/* The same rules over every row, both slots, and every kind of button, at random. */
static int random_pad_actions(int total) {
    unsigned seed = 12345;
#define RND(n) ((int)((seed = seed * 1103515245u + 12345u) >> 16) % (n))
    ps2_settings s;
    pad_state from, to;
    walk_rows();
    ps2_settings_defaults(&s);
    walk_get(&from, &s);
    for (int i = 0; i < total; i++) {
        int op = RND(100);
        op = op < 45 ? BIND : RND(RELOAD);       /* reloads are dearer: one in 200 */
        if (i % 200 == 199) op = RELOAD;
        if (op == COPY && from.layout == PS2_LAYOUT_CUSTOM) op = PICK_MODERN;
        const int act = RND(PS2_ACT_COUNT), slot = RND(PS2_BIND_SLOTS), kind = RND(4);
        const int code = kind == 0 ? 0
                       : kind == 1 ? PS2_PADBIND_BUTTON(RND(21))
                       : kind == 2 ? PS2_PADBIND_AXISDIR(i % 6, RND(2))
                                   : PS2_PADBIND_HATDIR(i % 2, RND(4));
        if (!walk_step(&from, &to, op, act, slot, code)) { printf("random: failed at %d\n", i); return 0; }
        from = to;
    }
#undef RND
    printf("random: %d actions checked\n", total);
    return 1;
}

/* Settings files as older versions, or a hand, might have left them. */
static void odd_file(const char *text) {
    FILE *f = fopen(ps2_settings_path(), "w");
    fputs(text, f);
    fclose(f);
    ps2_settings_load();
}

static int odd_pad_files(void) {
    int bad = 0;
#define EXPECT(c, what) do { if (!(c)) { printf("odd file: %s\n", what); bad++; } } while (0)
    walk_rows();
    odd_file("");
    EXPECT(ps2_cfg.pad_layout == PS2_LAYOUT_CLASSIC && !ps2_settings_has_custom_pad(&ps2_cfg)
           && !memcmp(ps2_cfg.pad, classic_rows, sizeof classic_rows), "empty file");

    /* V3.1's Modern, with and without the layout line */
    char modern[2000];
    snprintf(modern, sizeof modern, "[controller]\nl1 = %d 0\nl2 = %d 0\nr1 = %d 0\nr2 = %d 0\n"
             "square = %d 0\nselect = %d 0\n",
             modern_rows[PS2_ACT_L1][0], modern_rows[PS2_ACT_L2][0], modern_rows[PS2_ACT_R1][0],
             modern_rows[PS2_ACT_R2][0], modern_rows[PS2_ACT_SQUARE][0], modern_rows[PS2_ACT_SELECT][0]);
    odd_file(modern);
    EXPECT(ps2_cfg.pad_layout == PS2_LAYOUT_MODERN && !ps2_settings_pad_locked(&ps2_cfg)
           && !memcmp(ps2_cfg.pad, modern_rows, sizeof modern_rows), "V3.1 Modern rows");

    odd_file("[input]\ncontroller_layout = 1\n[controller]\ncross = 4 0\ntriangle = 0 0\n");
    EXPECT(ps2_cfg.pad_layout == PS2_LAYOUT_CUSTOM && ps2_cfg.pad[PS2_ACT_CROSS][0] == 4
           && ps2_cfg.pad[PS2_ACT_TRIANGLE][0] == 0, "remapped rows marked Modern");

    odd_file("[input]\ncontroller_layout = 99\n");
    EXPECT(ps2_cfg.pad_layout == PS2_LAYOUT_CUSTOM
           && !memcmp(ps2_cfg.pad, classic_rows, sizeof classic_rows), "layout out of range");
    odd_file("[input]\ncontroller_layout = -5\n");
    EXPECT(ps2_cfg.pad_layout == PS2_LAYOUT_CLASSIC, "negative layout");

    odd_file("[controller_custom]\ncross = 99999 -7\nnonsense = 1 2\nl1 = x\n");
    ps2_settings_set_pad_layout(&ps2_cfg, PS2_LAYOUT_CUSTOM);
    EXPECT(ps2_cfg.pad[PS2_ACT_CROSS][0] == 0 && ps2_cfg.pad[PS2_ACT_CROSS][1] == 0,
           "out-of-range Custom codes");

    /* an emptied Custom set stays empty through a switch and a restart */
    ps2_settings_defaults(&ps2_cfg);
    for (int a = 0; a < PS2_ACT_COUNT; a++)
        for (int k = 0; k < PS2_BIND_SLOTS; k++) ps2_settings_bind_pad(&ps2_cfg, a, k, 0);
    ps2_settings_set_pad_layout(&ps2_cfg, PS2_LAYOUT_CLASSIC);
    ps2_settings_save();
    ps2_settings_load();
    ps2_settings_set_pad_layout(&ps2_cfg, PS2_LAYOUT_CUSTOM);
    static const int none[PS2_ACT_COUNT][PS2_BIND_SLOTS];
    EXPECT(!memcmp(ps2_cfg.pad, none, sizeof none), "emptied Custom set came back filled");

    /* Native PS2 keeps the controls */
    ps2_settings_defaults(&ps2_cfg);
    ps2_settings_bind_pad(&ps2_cfg, PS2_ACT_CROSS, 0, 4);
    pad_state a, b;
    walk_get(&a, &ps2_cfg);
    ps2_settings_native(&ps2_cfg);
    walk_get(&b, &ps2_cfg);
    EXPECT(!memcmp(&a, &b, sizeof a), "Native PS2 changed the controls");
#undef EXPECT
    ps2_settings_defaults(&ps2_cfg);
    ps2_settings_save();
    return !bad;
}

int main(void) {
    static u8 ram[PS2_RAM_SIZE];
    for (unsigned p = 0; p < PS2_RAM_SIZE / PS2_PAGE_SIZE; p++) ps2_pt[p] = ram + p * PS2_PAGE_SIZE;
    ps2_ram = ram;

    ps2_settings_defaults(&ps2_cfg);
    const int want_preset = PS2_PRESET_HIGH;
    CHECK(ps2_cfg.preset == want_preset, "defaults are not High");
    CHECK(ps2_cfg.window_mode == PS2_WIN_BORDERLESS
          && ps2_cfg.fullscreen_type == PS2_WIN_BORDERLESS, "window mode default");
    CHECK(ps2_cfg.graphics_wait == 0 && ps2_cfg.frames_ahead == 2 && ps2_cfg.graphics_thread == 1
          && ps2_cfg.keep_skipped == 0 && ps2_cfg.ordered_display == 0,
          "timing defaults are not the usual behaviour");
    CHECK(ps2_cfg.small_date_copies == 0 && ps2_cfg.skip_tex_decode == 0,
          "trial options are not off by default");
    CHECK(ps2_cfg.ao == 1 && ps2_cfg.ao_strength > 0.249f && ps2_cfg.ao_strength < 0.251f,
          "ambient occlusion default is not on at 0.25");
    CHECK(ps2_settings_preset_matches(&ps2_cfg) == want_preset, "defaults do not match their preset");
    CHECK(ps2_cfg.texture_budget_mb == -1, "HD texture memory is not automatic by default (%d)",
          ps2_cfg.texture_budget_mb);
    CHECK(ps2_cfg.anisotropy == 8 && ps2_cfg.deinterlace == 1
          && ps2_cfg.fxaa == 1 && ps2_cfg.deband == 1 && feq(ps2_cfg.sharpen, 0.2f) && ps2_cfg.scale_filter == PS2_SCALE_SHARP
          && ps2_cfg.aspect == PS2_ASPECT_AUTO && ps2_cfg.present_mode == PS2_PRESENT_MAILBOX
          && ps2_cfg.window_w == 1280 && ps2_cfg.window_h == 896 && ps2_cfg.widescreen == 0
          && ps2_cfg.internal_res == 3,
          "defaults differ from the expected ones");
    for (int i = 0; i <= PS2_PRESET_ULTRA; i++) {
        ps2_settings s;
        ps2_settings_defaults(&s);
        ps2_settings_apply_preset(&s, i);
        CHECK(ps2_settings_preset_matches(&s) == i, "preset %d does not round-trip", i);
    }
    {
        ps2_settings s;
        ps2_settings_defaults(&s);
        s.anisotropy = 4;
        CHECK(ps2_settings_preset_matches(&s) == PS2_PRESET_CUSTOM, "edited preset not Custom");
        static const int res[4] = { 1, 2, 3, 4 };
        for (int i = 0; i <= PS2_PRESET_ULTRA; i++) {
            ps2_settings_apply_preset(&s, i);
            CHECK(s.internal_res == res[i], "preset %d internal resolution %d", i, s.internal_res);
        }
        ps2_settings_apply_preset(&s, PS2_PRESET_HIGH);
        s.internal_res = 0;
        CHECK(ps2_settings_preset_matches(&s) == PS2_PRESET_CUSTOM, "Auto resolution kept High");
    }

    {
        ps2_settings s = ps2_cfg;
        s.pad[PS2_ACT_CROSS][0] = 12345;
        ps2_settings_native(&s);
        CHECK(s.internal_res == 1 && s.fxaa == 0 && s.ao == 0 && s.deband == 0 && s.anisotropy == 0
              && feq(s.sharpen, 0.0f) && s.texture_replacements == 0 && s.graphics_auto == 0,
              "Native PS2 left a picture addition on");
        CHECK(s.game_169 == 0 && s.movie_fill == 0 && s.auto_continue == 0 && s.post_stall == 0
              && s.widescreen == 0 && feq(s.fov_extra, 0.0f) && s.audio_output == 0,
              "Native PS2 left an added feature on");
        CHECK(s.pad[PS2_ACT_CROSS][0] == 12345 && s.window_mode == ps2_cfg.window_mode,
              "Native PS2 changed bindings or the window");
    }
    CHECK(ps2_cfg.key[PS2_ACT_CROSS][0] == SDL_SCANCODE_X && ps2_cfg.key[PS2_ACT_START][0] == SDL_SCANCODE_RETURN
          && ps2_cfg.key[PS2_ACT_LS_UP][0] == SDL_SCANCODE_W && ps2_cfg.key[PS2_ACT_LS_UP][1] == SDL_SCANCODE_KP_8,
          "default keyboard map");
    CHECK(ps2_cfg.pad[PS2_ACT_CROSS][0] == PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_SOUTH)
          && ps2_cfg.pad[PS2_ACT_R2][0] == PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 1)
          && ps2_cfg.pad[PS2_ACT_LS_LEFT][0] == PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_LEFTX, 0),
          "default controller map");
    CHECK(ps2_cfg.deadzone == 0.0f && ps2_cfg.axis_scale == 1.0f && ps2_cfg.button_deadzone == 0.0f
          && ps2_cfg.invert[0] == 0 && ps2_cfg.invert[1] == 0 && ps2_cfg.diagonal == 1,
          "analog defaults");


    {
        /* graphics_auto: High on a card with its own memory, Medium on integrated
         * graphics, re-picked at each start until a graphics option is changed. */
        ps2_settings_defaults(&ps2_cfg);
        CHECK(ps2_cfg.graphics_auto == 1, "a new install does not pick its graphics");
        ps2_settings_set_gpu(1);
        CHECK(ps2_cfg.preset == PS2_PRESET_MEDIUM && ps2_cfg.internal_res == 2,
              "integrated graphics did not get Medium");
        CHECK(ps2_cfg.deband == 0, "debanding is on by default on integrated graphics");
        ps2_settings_set_gpu(0);
        CHECK(ps2_cfg.preset == PS2_PRESET_HIGH && ps2_cfg.internal_res == 3,
              "a graphics card did not get High");
        CHECK(ps2_cfg.deband == 1, "debanding is off by default on a graphics card");
        ps2_cfg.deband = 0;
        ps2_settings_save();
        CHECK(ps2_cfg.graphics_auto == 0, "turning debanding off kept the automatic choice");
        ps2_settings_defaults(&ps2_cfg);
        ps2_settings_set_gpu(1);
        ps2_settings_defaults(&ps2_cfg);
        CHECK(ps2_cfg.preset == PS2_PRESET_MEDIUM && ps2_cfg.graphics_auto == 1,
              "Reset on integrated graphics is not Medium");
        CHECK(ps2_cfg.deband == 0, "Reset on integrated graphics turned debanding on");
        ps2_settings_save();
        ps2_settings_load();
        ps2_settings_set_gpu(0);
        CHECK(ps2_cfg.graphics_auto == 1 && ps2_cfg.preset == PS2_PRESET_HIGH,
              "a saved automatic choice did not follow the graphics card");
        ps2_cfg.internal_res = 4;
        ps2_settings_save();
        CHECK(ps2_cfg.graphics_auto == 0, "a changed graphics option kept the automatic choice");
        ps2_settings_load();
        ps2_settings_set_gpu(1);
        CHECK(ps2_cfg.internal_res == 4 && ps2_cfg.graphics_auto == 0,
              "a chosen setting was replaced by the automatic one");
        FILE *f = fopen(ps2_settings_path(), "w");
        fprintf(f, "[graphics]\ninternal_resolution = 1\n");
        fclose(f);
        ps2_settings_load();
        ps2_settings_set_gpu(0);
        CHECK(ps2_cfg.graphics_auto == 0 && ps2_cfg.internal_res == 1,
              "a settings file without graphics_auto lost its graphics");
        ps2_settings_set_gpu(0);         /* later defaults are a card's (High) */
    }

    {
        ps2_settings_defaults(&ps2_cfg);
        const int l1 = ps2_cfg.pad[PS2_ACT_L1][0], l2 = ps2_cfg.pad[PS2_ACT_L2][0];
        CHECK(ps2_cfg.pad_layout == PS2_LAYOUT_CLASSIC, "default layout is not Classic");
        ps2_settings_set_pad_layout(&ps2_cfg, PS2_LAYOUT_MODERN);
        CHECK(ps2_cfg.pad[PS2_ACT_L1][0] == l2 && ps2_cfg.pad[PS2_ACT_L2][0] == l1, "Modern did not set L2 on L1");
        ps2_settings_save();
        ps2_settings_load();
        CHECK(ps2_cfg.pad_layout == PS2_LAYOUT_MODERN && ps2_cfg.pad[PS2_ACT_L1][0] == l2,
              "Modern layout did not survive a reload");
        ps2_settings_set_pad_layout(&ps2_cfg, PS2_LAYOUT_CLASSIC);
        CHECK(ps2_cfg.pad[PS2_ACT_L1][0] == l1, "Classic did not put L1 back");

        /* A remapped row is Custom, and picking a preset does not lose it. */
        const int y = PS2_PADBIND_BUTTON(3);
        ps2_cfg.pad[PS2_ACT_L1][0] = y;
        ps2_cfg.pad_layout = PS2_LAYOUT_CUSTOM;
        ps2_settings_set_pad_layout(&ps2_cfg, PS2_LAYOUT_MODERN);
        CHECK(ps2_cfg.pad[PS2_ACT_L1][0] == l2, "Modern did not replace the custom row");
        ps2_settings_save();
        ps2_settings_load();
        CHECK(ps2_cfg.pad_layout == PS2_LAYOUT_MODERN, "Modern was not kept beside a Custom set");
        ps2_settings_set_pad_layout(&ps2_cfg, PS2_LAYOUT_CUSTOM);
        CHECK(ps2_cfg.pad[PS2_ACT_L1][0] == y, "the Custom set did not come back");

        /* A preset beside a Custom set cannot be edited. */
        ps2_settings_set_pad_layout(&ps2_cfg, PS2_LAYOUT_CLASSIC);
        CHECK(ps2_settings_pad_locked(&ps2_cfg)
              && !ps2_settings_bind_pad(&ps2_cfg, PS2_ACT_CROSS, 1, PS2_PADBIND_BUTTON(1))
              && ps2_cfg.pad[PS2_ACT_CROSS][1] == 0 && ps2_cfg.pad_layout == PS2_LAYOUT_CLASSIC,
              "a preset beside a Custom set was edited");

        /* Resetting a preset's rows leaves the Custom set alone. */
        ps2_settings_set_pad_layout(&ps2_cfg, PS2_LAYOUT_MODERN);
        ps2_settings_reset_pad(&ps2_cfg);
        ps2_settings_set_pad_layout(&ps2_cfg, PS2_LAYOUT_CUSTOM);
        CHECK(ps2_cfg.pad[PS2_ACT_L1][0] == y, "reset to defaults overwrote the Custom set");

        /* Copying a preset to Custom replaces the set, then edits build on it. */
        ps2_settings_set_pad_layout(&ps2_cfg, PS2_LAYOUT_MODERN);
        ps2_settings_copy_to_custom_pad(&ps2_cfg);
        CHECK(ps2_cfg.pad_layout == PS2_LAYOUT_CUSTOM && ps2_cfg.pad[PS2_ACT_L1][0] == l2,
              "Set Custom to this layout did not copy Modern");
        ps2_settings_set_pad_layout(&ps2_cfg, PS2_LAYOUT_CLASSIC);
        ps2_settings_set_pad_layout(&ps2_cfg, PS2_LAYOUT_CUSTOM);
        CHECK(ps2_cfg.pad[PS2_ACT_L1][0] == l2, "the copied set did not come back");
        ps2_cfg.pad[PS2_ACT_L1][0] = y;

        /* An old file that says Classic over remapped rows loads as Custom. */
        ps2_cfg.pad_layout = PS2_LAYOUT_CLASSIC;
        ps2_settings_save();
        ps2_settings_load();
        CHECK(ps2_cfg.pad_layout == PS2_LAYOUT_CUSTOM && ps2_cfg.pad[PS2_ACT_L1][0] == y,
              "remapped rows did not load as Custom");
        ps2_settings_defaults(&ps2_cfg);
        ps2_settings_save();
    }

    CHECK(walk_pad_layouts(), "a controller action moved a button it should not have");
    CHECK(random_pad_actions(200000), "a random run moved a button it should not have");
    CHECK(odd_pad_files(), "an odd settings file changed the controls");

    {
        FILE *f = fopen(ps2_settings_path(), "w");
        fprintf(f, "[graphics]\nanisotropy = 7\npreset = 3\n[display]\nwindow_width = 10\naspect = 99\n"
                   "[analog]\ndeadzone = 5\naxis_scale = -4\nbutton_deadzone = -1\ninvert_left = 9\n"
                   "[keyboard]\ncross = 999999 -3\n");
        fclose(f);
        ps2_settings_load();
        CHECK(ps2_cfg.anisotropy == 0 && ps2_cfg.window_w == 320 && ps2_cfg.aspect == 4
              && ps2_cfg.key[PS2_ACT_CROSS][0] == 0 && ps2_cfg.key[PS2_ACT_CROSS][1] == 0,
              "hand-edited values were not clamped");
        CHECK(feq(ps2_cfg.deadzone, 1.0f) && feq(ps2_cfg.axis_scale, 0.01f)
              && ps2_cfg.button_deadzone == 0.0f && ps2_cfg.invert[0] == 3,
              "hand-edited analog values were not clamped");
        /* anisotropy 7 is clamped to 0, which leaves the High fields as Custom */
        CHECK(ps2_cfg.preset == PS2_PRESET_CUSTOM,
              "a preset name that the fields contradict was kept (%d)",
              ps2_cfg.preset);
        f = fopen(ps2_settings_path(), "w");
        fprintf(f, "[keyboard]\ncross = 4100 4353\n");
        fclose(f);
        ps2_settings_load();
        CHECK(ps2_cfg.key[PS2_ACT_CROSS][0] == PS2_KEYBIND_MOUSE(SDL_BUTTON_X1)
              && ps2_cfg.key[PS2_ACT_CROSS][1] == PS2_KEYBIND_WHEEL_DOWN,
              "hand-written mouse bindings were not read");
        f = fopen(ps2_settings_path(), "w");
        fprintf(f, "[graphics]\ninternal_resolution = 99\n");
        fclose(f);
        ps2_settings_load();
        CHECK(ps2_cfg.internal_res == PS2_INTERNAL_RES_MAX && ps2_cfg.preset == PS2_PRESET_CUSTOM,
              "internal resolution 99 was not clamped (%d)", ps2_cfg.internal_res);
        f = fopen(ps2_settings_path(), "w");
        fprintf(f, "[graphics]\ninternal_resolution = -3\n");
        fclose(f);
        ps2_settings_load();
        CHECK(ps2_cfg.internal_res == 0, "internal resolution -3 was not clamped (%d)", ps2_cfg.internal_res);
    }

    {
        FILE *f = fopen(ps2_settings_path(), "w");
        fprintf(f, "[analog]\nleft_shape = 0\nleft_deadzone = 0.268\nright_deadzone = 0.527\n"
                   "left_invert_x = 1\nleft_invert_y = 0\nright_invert_y = 1\n"
                   "trigger_press = 0.24\nstick_as_button = 0.5\n");
        fclose(f);
        ps2_settings_load();
        CHECK(ps2_cfg.deadzone == 0.0f && ps2_cfg.axis_scale == 1.0f && ps2_cfg.button_deadzone == 0.0f,
              "an old dead zone key changed the analog settings");
        CHECK(ps2_cfg.invert[0] == 1 && ps2_cfg.invert[1] == 2,
              "old per-stick inverts did not carry over (%d, %d)", ps2_cfg.invert[0], ps2_cfg.invert[1]);
    }

    {
        static const float dzs[] = { 0.0f, 0.1f, 0.25f };
        static const float scales[] = { 0.5f, 1.0f, 1.33f, 2.0f };
        long checked = 0;
        for (int dg = 0; dg < 2; dg++)
        for (size_t a = 0; a < sizeof dzs / sizeof dzs[0]; a++)
        for (size_t b = 0; b < sizeof scales / sizeof scales[0]; b++)
        for (int deg = 0; deg < 360; deg += 5) {
            float t = (float)deg * 3.14159265f / 180.0f, cx = cosf(t), cy = sinf(t);
            int lx = 0, ly = 0;
            u8 x = 127, y = 127;
            for (int k = 0; k <= 100; k++) {
                float r = (float)k / 100.0f;
                const float v[4] = { fmaxf(-cy * r, 0.0f), fmaxf(cy * r, 0.0f),
                                     fmaxf(-cx * r, 0.0f), fmaxf(cx * r, 0.0f) };
                int ox, oy;
                ps2_pad_stick(dzs[a], scales[b], dg, 0, v, NULL, &x, &y);
                ox = x - 127;
                oy = y - 127;
                checked++;
                if (k == 0) CHECK(ox == 0 && oy == 0, "centre is not 0x7F (%u, %u)", x, y);
                CHECK(abs(ox) >= abs(lx) && abs(oy) >= abs(ly),
                      "stick at %d degrees moved back as it was pushed further (%d%%)", deg, k);
                CHECK(ox * cx >= -1e-3f && oy * cy >= -1e-3f,
                      "stick at %d degrees came out on the wrong side (%u, %u)", deg, x, y);
                lx = ox;
                ly = oy;
            }
            if (dg && scales[b] >= 1.0f)
                CHECK(lx == -127 || lx == 128 || ly == -127 || ly == 128,
                      "full deflection at %d degrees did not reach the edge (%d, %d)", deg, lx, ly);
            if (dg || scales[b] <= 1.0f) {
                float gx = (float)lx, gy = (float)ly;   /* as sent: the game's centre bends only tiny axes */
                float da = fabsf(atan2f(gy, gx) - atan2f(cy, cx));
                if (da > 3.14159265f) da = 2.0f * 3.14159265f - da;
                CHECK(da < 1.5f * 3.14159265f / 180.0f,
                      "full deflection at %d degrees came out at another angle (%u, %u)", deg, x, y);
            }
        }
        printf("stick: %ld positions checked\n", checked);
    }

    {
        ps2_settings d;
        ps2_settings_defaults(&d);
        for (int deg = 0; deg < 360; deg += 5) {
            float t = (float)deg * 3.14159265f / 180.0f, cx = cosf(t), cy = sinf(t);
            float m = fmaxf(fabsf(cx), fabsf(cy));
            for (int k = 0; k <= 100; k += 5) {
                float r = (float)k / 100.0f;
                const float v[4] = { fmaxf(-cy * r, 0.0f), fmaxf(cy * r, 0.0f),
                                     fmaxf(-cx * r, 0.0f), fmaxf(cx * r, 0.0f) };
                u8 x, y;
                ps2_pad_stick(d.deadzone, d.axis_scale, d.diagonal, 0, v, NULL, &x, &y);
                CHECK(fabsf(game_axis(x) - fabsf(cx) * r / m) < 0.03f
                      && fabsf(game_axis(y) - fabsf(cy) * r / m) < 0.03f,
                      "the game does not read %d%% at %d degrees as pushed (%.2f, %.2f)",
                      k, deg, (double)game_axis(x), (double)game_axis(y));
            }
        }
    }

    {
        u8 x, y, p;
        CHECK(ps2_pad_axis_value(-32768, 0) == 1.0f && ps2_pad_axis_value(32767, 1) == 1.0f
              && ps2_pad_axis_value(-1, 1) == 0.0f && ps2_pad_axis_value(16384, 0) == 0.0f,
              "axis values");
        our_stick(0.0f, 1.33f, 0, 0, 32767, 32767, &x, &y);
        CHECK(x == 255 && y == 255, "right and down (%u, %u)", x, y);
        our_stick(0.0f, 1.33f, 0, 0, -32768, -32768, &x, &y);
        CHECK(x == 0 && y == 0, "left and up (%u, %u)", x, y);
        our_stick(0.0f, 1.33f, 0, 0, 16384, 0, &x, &y);
        CHECK(fabsf(game_axis(x) - 0.665f) < 0.02f && y == 127, "half right at 133%% (%u)", x);
        our_stick(0.0f, 1.33f, 0, 0, 24700, 0, &x, &y);
        CHECK(x == 255, "133%% does not saturate by 75.4%% of travel (%u)", x);
        our_stick(0.25f, 1.0f, 0, 0, 6553, 0, &x, &y);
        CHECK(x == 127 && y == 127, "20%% inside a 25%% dead zone (%u)", x);
        our_stick(0.25f, 1.0f, 0, 0, 9830, 0, &x, &y);
        CHECK(fabsf(game_axis(x) - 0.0667f) < 0.025f,
              "30%% outside a 25%% dead zone does not start again from zero (%u)", x);
        our_stick(0.25f, 1.0f, 0, 0, 6553, 6553, &x, &y);
        CHECK(x > 127 && x == y, "the dead zone is not radial (%u, %u)", x, y);
        our_stick(0.0f, 1.33f, 0, 1, 32767, 32767, &x, &y);
        CHECK(x == 0 && y == 255, "invert left/right (%u, %u)", x, y);
        our_stick(0.0f, 1.33f, 0, 2, 32767, 32767, &x, &y);
        CHECK(x == 255 && y == 0, "invert up/down (%u, %u)", x, y);
        {
            const float centre[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            const float both[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
            const float tiny[4] = { 0.0f, 0.0f, 0.0f, 0.02f };
            const float diag[4] = { 0.0f, 0.02f, 0.0f, 0.1f };
            const float corner[4] = { 0.0f, 0.7071f, 0.0f, 0.7071f };
            ps2_pad_stick(0.0f, 1.33f, 0, 0, both, NULL, &x, &y);
            CHECK(x == 127 && y == 127, "opposing directions do not cancel (%u, %u)", x, y);
            ps2_pad_stick(0.0f, 1.0f, 1, 0, centre, NULL, &x, &y);
            CHECK(x == 127 && y == 127, "a centred stick moved (%u, %u)", x, y);
            ps2_pad_stick(0.0f, 1.0f, 0, 0, tiny, NULL, &x, &y);
            CHECK(x == 130 && y == 127, "2%% right is not sent as it is (%u)", x);
            ps2_pad_stick(0.0f, 1.0f, 0, 0, diag, NULL, &x, &y);
            CHECK(y == 130 && x == 140, "the axes are not sent as they are (%u, %u)", x, y);
            ps2_pad_stick(0.25f, 1.0f, 0, 0, tiny, NULL, &x, &y);
            CHECK(x == 127 && y == 127, "a stick inside the dead zone moved (%u)", x);
            ps2_pad_stick(0.0f, 1.0f, 1, 0, corner, NULL, &x, &y);
            CHECK(x == 255 && y == 255, "diagonal correction did not reach the corner (%u, %u)", x, y);
        }
        {
            const float none[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            const float right[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
            const float half_diag[4] = { 0.0f, 0.5f, 0.0f, 0.5f };
            const float half_left[4] = { 0.0f, 0.0f, 0.5f, 0.0f };
            const float key_mouse[4] = { 0.0f, 0.0f, 0.3f, 1.0f };
            ps2_pad_stick(0.25f, 2.0f, 1, 3, none, half_diag, &x, &y);
            CHECK(x == 191 && y == 191, "the controller settings changed the mouse (%u, %u)", x, y);
            ps2_pad_stick(0.0f, 1.0f, 0, 0, right, half_left, &x, &y);
            CHECK(x == 255 && y == 127, "the larger of controller and mouse did not win (%u)", x);
            ps2_pad_stick(0.0f, 1.0f, 0, 0, none, key_mouse, &x, &y);
            CHECK(fabsf(game_axis(x) - 0.7f) < 0.02f && y == 127,
                  "a key and the mouse pushing apart did not leave the difference (%u)", x);
            /* a stick resting one byte either side of centre, as 8-bit controllers do */
            CHECK(game_axis(126) == 0.0f && game_axis(127) == 0.0f && game_axis(128) == 0.0f
                  && game_axis(129) == 0.0f && game_axis(0) == 1.0f && game_axis(255) > 0.99f,
                  "the game's centre");
        }

        CHECK(ps2_pad_trigger(0.0f, 0.5f, &p) == 1 && p == 127, "half trigger (%u)", p);
        CHECK(ps2_pad_trigger(0.0f, 0.0f, &p) == 0 && p == 0, "released trigger");
        CHECK(ps2_pad_trigger(0.0f, 1.0f / 32767.0f, &p) == 1 && p == 0, "a trigger is held above zero");
        CHECK(ps2_pad_trigger(0.6f, 0.5f, &p) == 0 && p == 0, "trigger inside its dead zone");
        CHECK(ps2_pad_trigger(0.6f, 0.7f, &p) == 1 && p == 178, "trigger past its dead zone (%u)", p);
        CHECK(ps2_pad_button(0.0f, 1.0f) == 1 && ps2_pad_button(0.0f, 0.0f) == 0, "button");
        CHECK(ps2_pad_button(0.5f, 0.4f) == 0 && ps2_pad_button(0.5f, 0.5f) == 1, "button dead zone");
    }

    {
        ps2_w32(0x00440828u, 0x440315C2u);
        ps2_w32(0x0044082Cu, 0x441013D7u);
        ps2_cfg.widescreen = 1;
        ps2_settings_apply_game_patches();
        CHECK(ps2_r32(0x00440828u) == 0x43D638F3u && ps2_r32(0x0044082Cu) == 0x43EB7385u, "patch not applied");
        ps2_cfg.widescreen = 0;
        ps2_settings_apply_game_patches();
        CHECK(ps2_r32(0x00440828u) == 0x440315C2u && ps2_r32(0x0044082Cu) == 0x441013D7u, "patch not removed");
        ps2_w32(0x00440828u, 0x12345678u);
        ps2_cfg.widescreen = 1;
        ps2_settings_apply_game_patches();
        CHECK(ps2_r32(0x00440828u) == 0x12345678u, "patch overwrote an unexpected value");
    }

    {
        /* what the joystick and disc code keep in the file */
        static const char disc[] = "C:/Games/PS2 #1/Ace Combat 5 (USA).iso";
        ps2_settings_defaults(&ps2_cfg);
        ps2_cfg.pad[PS2_ACT_UP][1] = PS2_PADBIND_HATDIR(0, 0);
        ps2_cfg.pad[PS2_ACT_LEFT][1] = PS2_PADBIND_HATDIR(0, 3);
        ps2_cfg.diagonal = 0;
        ps2_cfg.interp_fps = 144;
        snprintf(ps2_cfg.disc_path, sizeof ps2_cfg.disc_path, "%s", disc);
        ps2_settings_save();
        ps2_settings_defaults(&ps2_cfg);
        ps2_settings_load();
        CHECK(!strcmp(ps2_cfg.disc_path, disc), "disc_path did not round-trip ('%s')", ps2_cfg.disc_path);
        CHECK(ps2_cfg.pad[PS2_ACT_UP][1] == PS2_PADBIND_HATDIR(0, 0)
              && ps2_cfg.pad[PS2_ACT_LEFT][1] == PS2_PADBIND_HATDIR(0, 3), "hat bindings did not round-trip");
        CHECK(ps2_cfg.diagonal == 0 && ps2_cfg.interp_fps == 144, "diagonal or interp_fps did not round-trip");
        CHECK(!strcmp(ps2_padbind_name_ex(PS2_PADBIND_HATDIR(0, 0), 0), "Hat 1 Up")
              && !strcmp(ps2_padbind_name_ex(PS2_PADBIND_AXISDIR(2, 1), 0), "Axis 3+")
              && !strcmp(ps2_padbind_name_ex(PS2_PADBIND_BUTTON(0), 0), "Button 1"),
              "joystick binding labels");
        ps2_settings_defaults(&ps2_cfg);
    }

    {
        ps2_map_zoom_state z = { 0, 0, 0 };
        CHECK(ps2_map_zoom_update(&z, 0, 1) == -1 && ps2_map_zoom_update(&z, 0, 0) == -1, "a press in a menu moved the map zoom");
        CHECK(ps2_map_zoom_update(&z, 1, 0) == 0, "a flight did not start at standard");
        CHECK(ps2_map_zoom_update(&z, 1, 1) == 1 && ps2_map_zoom_update(&z, 1, 1) == 1, "one press was not one step");
        CHECK(ps2_map_zoom_update(&z, 0, 0) == -1 && ps2_map_zoom_update(&z, 1, 0) == 1, "a pause lost the map zoom");
        CHECK(ps2_map_zoom_update(&z, 2, 0) == 0, "the next flight kept the map zoom");
    }
    {
        ps2_settings s;
        float px = 0.0f, py = 0.0f;
        ps2_settings_defaults(&s);
        CHECK(s.mouse_flight == 0 && feq(s.mouse_sens, 0.6f) && feq(s.mouse_sens_y, 1.5f) && feq(s.mouse_centering, 3.0f) && feq(s.mouse_centering_y, 3.0f)
              && s.mouse_return_roll == 1 && s.mouse_return_pitch == 1 && s.mouse_invert == 1,
              "mouse flight defaults");
        s.mouse_centering = s.mouse_centering_y = 0.0f; s.mouse_sens = 1.0f; s.mouse_sens_y = 1.0f;
        ps2_mouse_stick_step(&s, &px, &py, 400.0f, 0.0f, 0.016f);
        CHECK(feq(px, 1.0f) && feq(py, 0.0f), "400 pixels is not full deflection (%f)", px);
        px = py = 0.0f; s.mouse_sens_y = 2.0f;
        ps2_mouse_stick_step(&s, &px, &py, 0.0f, 100.0f, 0.016f);
        CHECK(feq(py, 0.5f), "pitch sensitivity is separate (%f)", py);
        px = py = 0.0f; s.mouse_sens_y = 1.0f;
        ps2_mouse_stick_step(&s, &px, &py, 4000.0f, -4000.0f, 0.016f);
        CHECK(feq(px, 1.0f) && feq(py, -1.0f), "the mouse stick is not limited to -1..1");
        px = py = 0.0f;
        ps2_mouse_stick_step(&s, &px, &py, 0.0f, 200.0f, 0.016f);
        CHECK(feq(py, 0.5f), "default: mouse towards you pulls the stick back (%f)", py);
        px = py = 0.0f;
        s.mouse_invert = 0;
        ps2_mouse_stick_step(&s, &px, &py, 0.0f, 200.0f, 0.016f);
        CHECK(feq(py, -0.5f), "invert off (%f)", py);
        s.mouse_centering = 1.0f;
        px = 1.0f; py = 0.0f;
        ps2_mouse_stick_step(&s, &px, &py, 0.0f, 0.0f, 1.0f);
        CHECK(px > 0.36f && px < 0.37f, "centring after one second (%f)", px);
        s.mouse_centering_y = 0.0f; px = py = 1.0f;
        ps2_mouse_stick_step(&s, &px, &py, 0.0f, 0.0f, 1.0f);
        CHECK(px < 0.37f && feq(py, 1.0f), "roll and pitch do not spring back separately (%f, %f)", px, py);
        s.mouse_centering_y = 1.0f; s.mouse_return_roll = 0; px = py = 1.0f;
        ps2_mouse_stick_step(&s, &px, &py, 0.0f, 0.0f, 1.0f);
        CHECK(feq(px, 1.0f) && py < 0.37f, "a switched off axis springs back (%f, %f)", px, py);
        {
            /* stick up, down, left, right: a controller resting slightly down and right */
            const float pad[4] = { 0.0f, 0.02f, 0.0f, 0.02f };
            float v[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            unsigned char x, y;
            ps2_mouse_axis(&v[0], &v[1], -1.0f);
            ps2_mouse_axis(&v[2], &v[3], -1.0f);
            ps2_pad_stick(0.0f, 1.0f, 1, 0, pad, v, &x, &y);
            CHECK(x == 0 && y == 0, "drift cancels the mouse (%u, %u)", x, y);
        }
        {
            float l2 = 0.0f, r2 = 0.0f;
            s.mouse_yaw = 0.0f;
            ps2_mouse_yaw(&s, -1.0f, &l2, &r2);
            CHECK(feq(l2, 0.0f) && feq(r2, 0.0f), "yaw with roll is off but yaws");
            s.mouse_yaw = 0.5f;
            ps2_mouse_yaw(&s, -1.0f, &l2, &r2);
            CHECK(feq(l2, 0.5f) && feq(r2, 0.0f), "mouse left does not yaw left (%f, %f)", l2, r2);
            l2 = 0.0f;
            ps2_mouse_yaw(&s, 0.8f, &l2, &r2);
            CHECK(feq(l2, 0.0f) && feq(r2, 0.4f), "mouse right does not yaw right (%f, %f)", l2, r2);
            r2 = 0.0f;
            ps2_mouse_yaw(&s, 0.01f, &l2, &r2);
            CHECK(feq(r2, 0.0f), "a stick almost home holds the yaw button");
        }
        CHECK(s.map_zoom_cycle == 1 && ps2_map_zoom_pressure(&s, 0) == 0 && ps2_map_zoom_pressure(&s, 1) == 128
              && ps2_map_zoom_pressure(&s, 2) == 255 && ps2_map_zoom_pressure(&s, 3) == 0, "map zoom defaults");
        s.mouse_flight = 1;
        ps2_settings_native(&s);
        CHECK(s.map_zoom_cycle == 0, "Native PS2 left the map zoom stepping on");
        CHECK(s.mouse_flight == 0, "Native PS2 left mouse flight on");
        CHECK(!strcmp(ps2_key_name(PS2_KEYBIND_MOUSE(1)), "Mouse left")
              && !strcmp(ps2_key_name(PS2_KEYBIND_MOUSE(4)), "Mouse side 1 (back)")
              && !strcmp(ps2_key_name(PS2_KEYBIND_MOUSE(7)), "Mouse button 7")
              && !strcmp(ps2_key_name(PS2_KEYBIND_WHEEL_UP), "Mouse wheel up"), "mouse binding names");
    }

    {
        /* Native PS2: the game on 4:3 once, then its own menu decides. */
        ps2_w32(0x004432ACu, 0x00200000u);
        ps2_w8(0x00200000u, 1u);
        ps2_settings_native(&ps2_cfg);
        ps2_settings_game_to_43();
        ps2_settings_apply_game_patches();
        CHECK(!ps2_game_is_169(), "Native PS2 left the game on 16:9");
        ps2_w8(0x00200000u, 1u);
        ps2_settings_apply_game_patches();
        CHECK(ps2_game_is_169(), "the game's own 16:9 choice was overridden afterwards");
        ps2_w32(0x004432ACu, 0u);
        ps2_settings_defaults(&ps2_cfg);
    }

    {
        ps2_settings d;
        ps2_settings_defaults(&d);
        CHECK(d.record_seen_textures == 0 && d.texture_pack_autoscan == 0,
              "texture pack options are not off by default");
        ps2_settings_defaults(&ps2_cfg);
        ps2_cfg.record_seen_textures = 1;
        ps2_cfg.texture_pack_autoscan = 1;
        ps2_settings_save();
        ps2_settings_defaults(&ps2_cfg);
        ps2_settings_load();
        CHECK(ps2_cfg.record_seen_textures == 1 && ps2_cfg.texture_pack_autoscan == 1,
              "texture pack options did not survive a save and load");
        FILE *f = fopen(ps2_settings_path(), "w");
        fprintf(f, "[graphics]\nrecord_seen_textures = 7\ntexture_pack_autoscan = -2\n");
        fclose(f);
        ps2_settings_load();
        CHECK(ps2_cfg.record_seen_textures == 1 && ps2_cfg.texture_pack_autoscan == 0,
              "texture pack options were not clamped (%d, %d)", ps2_cfg.record_seen_textures,
              ps2_cfg.texture_pack_autoscan);
    }
    {
        ps2_settings d;
        ps2_settings_defaults(&d);
        CHECK(d.texture_panel_fix == 1 && d.texture_ground_shade == 1,
              "the flat panel shade or the ground shading is not on by default");
        ps2_settings_defaults(&ps2_cfg);
        ps2_cfg.texture_panel_fix = 0;
        ps2_cfg.texture_ground_shade = 0;
        ps2_settings_save();
        ps2_settings_defaults(&ps2_cfg);
        ps2_settings_load();
        CHECK(ps2_cfg.texture_panel_fix == 0 && ps2_cfg.texture_ground_shade == 0,
              "texture_panel_fix or texture_ground_shade did not survive a save and load");
        FILE *f = fopen(ps2_settings_path(), "w");
        fprintf(f, "[graphics]\ntexture_panel_fix = 5\ntexture_ground_shade = -3\n");
        fclose(f);
        ps2_settings_load();
        CHECK(ps2_cfg.texture_panel_fix == 2 && ps2_cfg.texture_ground_shade == 0,
              "texture options were not clamped (%d, %d)", ps2_cfg.texture_panel_fix,
              ps2_cfg.texture_ground_shade);
    }

    printf("settings test: %s\n", fails ? "FAILED" : "all checks passed");
    return fails ? 1 : 0;
}
