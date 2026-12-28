#include "ps2_runtime.h"
#include "ps2_settings.h"
#include "ps2_vk.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>

ps2_settings ps2_cfg;

static atomic_int cfg_dirty;
static atomic_int cfg_save_pending;
static int cfg_file_disabled;
static char cfg_path[1024];

static const char *const act_names[PS2_ACT_COUNT] = {
    "Select", "L3", "R3", "Start",
    "D-pad Up", "D-pad Right", "D-pad Down", "D-pad Left",
    "L2", "R2", "L1", "R1",
    "Triangle", "Circle", "Cross", "Square",
    "Left stick Up", "Left stick Down", "Left stick Left", "Left stick Right",
    "Right stick Up", "Right stick Down", "Right stick Left", "Right stick Right",
};

static const char *const act_keys[PS2_ACT_COUNT] = {
    "select", "l3", "r3", "start", "up", "right", "down", "left",
    "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square",
    "lstick_up", "lstick_down", "lstick_left", "lstick_right",
    "rstick_up", "rstick_down", "rstick_left", "rstick_right",
};

static const char *const pad_button_names[] = {
    "South (A / Cross)", "East (B / Circle)", "West (X / Square)",
    "North (Y / Triangle)", "Back / Select", "Guide", "Start",
    "Left stick click", "Right stick click", "Left bumper", "Right bumper",
    "D-pad Up", "D-pad Down", "D-pad Left", "D-pad Right", "Misc",
    "Right paddle 1", "Left paddle 1", "Right paddle 2", "Left paddle 2",
    "Touchpad", "Misc 2", "Misc 3", "Misc 4", "Misc 5", "Misc 6",
};

const char *ps2_action_name(int act) {
    return act >= 0 && act < PS2_ACT_COUNT ? act_names[act] : "?";
}

const char *ps2_key_name(int scancode) {
    static char mouse[24];
    const char *n;
    if (scancode <= 0) return "-";
    if (scancode == PS2_KEYBIND_WHEEL_UP) return "Mouse wheel up";
    if (scancode == PS2_KEYBIND_WHEEL_DOWN) return "Mouse wheel down";
    if (scancode > PS2_KEYBIND_MOUSE_BASE) {
        int b = scancode - PS2_KEYBIND_MOUSE_BASE;
        static const char *const names[] = { "", "Mouse left", "Mouse middle", "Mouse right",
                                             "Mouse side 1 (back)", "Mouse side 2 (forward)" };
        if (b < 6) return names[b];
        snprintf(mouse, sizeof mouse, "Mouse button %d", b);
        return mouse;
    }
    n = SDL_GetScancodeName((SDL_Scancode)scancode);
    return n && *n ? n : "Unknown key";
}

const char *ps2_padbind_name_ex(int code, int is_gamepad) {
    static char buf[4][48];
    static unsigned next;
    char *out = buf[next++ % 4];
    if (code <= 0 || code > PS2_PADBIND_MAX) return "-";
    if (code & PS2_PADBIND_HAT) {
        static const char *const dirs[4] = { "Up", "Right", "Down", "Left" };
        int hat = (code & 0xFF) >> 2, dir = code & 3;
        snprintf(out, 48, "Hat %d %s", hat + 1, dirs[dir]);
        return out;
    }
    if (code & PS2_PADBIND_AXIS) {
        int axis = (code & 0xFF) >> 1, pos = code & 1;
        if (is_gamepad) {
            switch (axis) {
            case SDL_GAMEPAD_AXIS_LEFTX:  return pos ? "Left stick Right" : "Left stick Left";
            case SDL_GAMEPAD_AXIS_LEFTY:  return pos ? "Left stick Down" : "Left stick Up";
            case SDL_GAMEPAD_AXIS_RIGHTX: return pos ? "Right stick Right" : "Right stick Left";
            case SDL_GAMEPAD_AXIS_RIGHTY: return pos ? "Right stick Down" : "Right stick Up";
            case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:  return "Left trigger";
            case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: return "Right trigger";
            default: break;
            }
        }
        snprintf(out, 48, "Axis %d%c", axis + 1, pos ? '+' : '-');
        return out;
    }
    if (is_gamepad && code - 1 < (int)(sizeof pad_button_names / sizeof pad_button_names[0]))
        return pad_button_names[code - 1];
    snprintf(out, 48, "Button %d", code);
    return out;
}

const char *ps2_padbind_name(int code) {
    return ps2_padbind_name_ex(code, 1);
}

void ps2_settings_default_bindings(ps2_settings *s, int keyboard, int pad) {
    if (keyboard) {
        memset(s->key, 0, sizeof s->key);
        s->key[PS2_ACT_START][0]    = SDL_SCANCODE_RETURN;
        s->key[PS2_ACT_SELECT][0]   = SDL_SCANCODE_RSHIFT;
        s->key[PS2_ACT_UP][0]       = SDL_SCANCODE_UP;
        s->key[PS2_ACT_DOWN][0]     = SDL_SCANCODE_DOWN;
        s->key[PS2_ACT_LEFT][0]     = SDL_SCANCODE_LEFT;
        s->key[PS2_ACT_RIGHT][0]    = SDL_SCANCODE_RIGHT;
        s->key[PS2_ACT_CROSS][0]    = SDL_SCANCODE_X;
        s->key[PS2_ACT_SQUARE][0]   = SDL_SCANCODE_Z;
        s->key[PS2_ACT_CIRCLE][0]   = SDL_SCANCODE_S;
        s->key[PS2_ACT_TRIANGLE][0] = SDL_SCANCODE_A;
        s->key[PS2_ACT_L1][0]       = SDL_SCANCODE_Q;
        s->key[PS2_ACT_R1][0]       = SDL_SCANCODE_E;
        s->key[PS2_ACT_L2][0]       = SDL_SCANCODE_1;
        s->key[PS2_ACT_R2][0]       = SDL_SCANCODE_3;
        s->key[PS2_ACT_LS_UP][0]    = SDL_SCANCODE_W;
        s->key[PS2_ACT_LS_UP][1]    = SDL_SCANCODE_KP_8;
        s->key[PS2_ACT_LS_DOWN][0]  = SDL_SCANCODE_KP_2;
        s->key[PS2_ACT_LS_LEFT][0]  = SDL_SCANCODE_KP_4;
        s->key[PS2_ACT_LS_RIGHT][0] = SDL_SCANCODE_KP_6;
    }
    if (pad) {
        memset(s->pad, 0, sizeof s->pad);
        s->pad[PS2_ACT_CROSS][0]    = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_SOUTH);
        s->pad[PS2_ACT_CIRCLE][0]   = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_EAST);
        s->pad[PS2_ACT_SQUARE][0]   = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_WEST);
        s->pad[PS2_ACT_TRIANGLE][0] = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_NORTH);
        s->pad[PS2_ACT_SELECT][0]   = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_BACK);
        s->pad[PS2_ACT_START][0]    = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_START);
        s->pad[PS2_ACT_L3][0]       = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_LEFT_STICK);
        s->pad[PS2_ACT_R3][0]       = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_RIGHT_STICK);
        s->pad[PS2_ACT_L1][0]       = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        s->pad[PS2_ACT_R1][0]       = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
        s->pad[PS2_ACT_UP][0]       = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_DPAD_UP);
        s->pad[PS2_ACT_DOWN][0]     = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        s->pad[PS2_ACT_LEFT][0]     = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
        s->pad[PS2_ACT_RIGHT][0]    = PS2_PADBIND_BUTTON(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
        s->pad[PS2_ACT_L2][0] = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 1);
        s->pad[PS2_ACT_R2][0] = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 1);
        s->pad[PS2_ACT_LS_UP][0]    = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_LEFTY, 0);
        s->pad[PS2_ACT_LS_DOWN][0]  = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_LEFTY, 1);
        s->pad[PS2_ACT_LS_LEFT][0]  = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_LEFTX, 0);
        s->pad[PS2_ACT_LS_RIGHT][0] = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_LEFTX, 1);
        s->pad[PS2_ACT_RS_UP][0]    = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_RIGHTY, 0);
        s->pad[PS2_ACT_RS_DOWN][0]  = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_RIGHTY, 1);
        s->pad[PS2_ACT_RS_LEFT][0]  = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_RIGHTX, 0);
        s->pad[PS2_ACT_RS_RIGHT][0] = PS2_PADBIND_AXISDIR(SDL_GAMEPAD_AXIS_RIGHTX, 1);
    }
}

static int clampi(int v, int lo, int hi);

static void swap_pad(ps2_settings *s, int a, int b) {
    for (int k = 0; k < PS2_BIND_SLOTS; k++) {
        int t = s->pad[a][k];
        s->pad[a][k] = s->pad[b][k];
        s->pad[b][k] = t;
    }
}

/* The rows Classic or Modern puts in the controller table. */
static void layout_rows(ps2_settings *s, int layout) {
    ps2_settings_default_bindings(s, 0, 1);
    if (layout != PS2_LAYOUT_MODERN) return;
    swap_pad(s, PS2_ACT_L1, PS2_ACT_L2);
    swap_pad(s, PS2_ACT_R1, PS2_ACT_R2);
    swap_pad(s, PS2_ACT_SQUARE, PS2_ACT_SELECT);
}

int ps2_settings_has_custom_pad(const ps2_settings *s) {
    return s->pad_layout == PS2_LAYOUT_CUSTOM || s->pad_custom_saved;
}

static void keep_custom_pad(ps2_settings *s) {
    memcpy(s->pad_custom, s->pad, sizeof s->pad);
    s->pad_custom_saved = 1;
}

void ps2_settings_set_pad_layout(ps2_settings *s, int layout) {
    layout = clampi(layout, PS2_LAYOUT_CLASSIC, PS2_LAYOUT_CUSTOM);
    if (s->pad_layout == layout) return;
    if (s->pad_layout == PS2_LAYOUT_CUSTOM) keep_custom_pad(s);
    if (layout != PS2_LAYOUT_CUSTOM) {
        layout_rows(s, layout);
    } else if (ps2_settings_has_custom_pad(s)) {
        memcpy(s->pad, s->pad_custom, sizeof s->pad);
    }   /* with no Custom set saved yet, it starts from the rows on screen */
    s->pad_layout = layout;
}

/* Once a Custom set exists, Classic's and Modern's rows cannot be edited: an
 * edit would have to replace that set, or swap it onto the screen. */
int ps2_settings_pad_locked(const ps2_settings *s) {
    return s->pad_layout != PS2_LAYOUT_CUSTOM && ps2_settings_has_custom_pad(s);
}

/* A remap changes the row edited, takes the button off any other row, and
 * changes nothing else. */
int ps2_settings_bind_pad(ps2_settings *s, int act, int slot, int code) {
    if (ps2_settings_pad_locked(s)) return 0;
    if (s->pad[act][slot] == code) return 1;
    if (code > 0)
        for (int a = 0; a < PS2_ACT_COUNT; a++)
            for (int k = 0; k < PS2_BIND_SLOTS; k++)
                if (s->pad[a][k] == code) s->pad[a][k] = 0;
    s->pad[act][slot] = code;
    s->pad_layout = PS2_LAYOUT_CUSTOM;
    return 1;
}

void ps2_settings_reset_pad(ps2_settings *s) {
    if (s->pad_layout == PS2_LAYOUT_CUSTOM) {
        keep_custom_pad(s);
        s->pad_layout = PS2_LAYOUT_CLASSIC;
    }
    layout_rows(s, s->pad_layout);
}

void ps2_settings_copy_to_custom_pad(ps2_settings *s) {
    keep_custom_pad(s);
    s->pad_layout = PS2_LAYOUT_CUSTOM;
}

/* A file that says Classic or Modern but has other rows (hand edited, or
 * remapped before Custom existed) is Custom: its rows are left as they are. */
static void detect_pad_layout(ps2_settings *s) {
    ps2_settings rows;
    if (s->pad_layout == PS2_LAYOUT_CUSTOM) return;
    memset(&rows, 0, sizeof rows);
    for (int layout = PS2_LAYOUT_CLASSIC; layout <= PS2_LAYOUT_MODERN; layout++) {
        layout_rows(&rows, layout);
        if (!memcmp(s->pad, rows.pad, sizeof s->pad)) {
            s->pad_layout = layout;
            return;
        }
    }
    s->pad_layout = PS2_LAYOUT_CUSTOM;
}

typedef struct {
    int internal_res, tex_filter, anisotropy, deinterlace, fxaa, scale_filter;
    float sharpen;
} preset_def;

static const preset_def presets[4] = {
     { 1, PS2_TEXFILTER_GAME,  0, 1, 0, PS2_SCALE_BILINEAR, 0.00f },
     { 2, PS2_TEXFILTER_GAME,  4, 1, 0, PS2_SCALE_BILINEAR, 0.00f },
     { 3, PS2_TEXFILTER_GAME,  8, 1, 1, PS2_SCALE_SHARP,    0.20f },
     { 4, PS2_TEXFILTER_GAME, 16, 1, 1, PS2_SCALE_SHARP,    0.20f },
};

void ps2_settings_apply_preset(ps2_settings *s, int preset) {
    const preset_def *p;
    if (preset < 0 || preset > PS2_PRESET_ULTRA) return;
    p = &presets[preset];
    s->preset       = preset;
    s->internal_res = p->internal_res;
    s->tex_filter   = p->tex_filter;
    s->anisotropy   = p->anisotropy;
    s->deinterlace  = p->deinterlace;
    s->fxaa         = p->fxaa;
    s->scale_filter = p->scale_filter;
    s->sharpen      = p->sharpen;
}

static int gpu_integrated = -1;       /* -1 until the renderer says */

int ps2_settings_auto_preset(void) {
    return gpu_integrated < 0 ? -1 : gpu_integrated ? PS2_PRESET_MEDIUM : PS2_PRESET_HIGH;
}

void ps2_settings_set_gpu(int integrated) {
    gpu_integrated = integrated != 0;
    if (!ps2_cfg.graphics_auto) return;
    ps2_settings_apply_preset(&ps2_cfg, ps2_settings_auto_preset());
    ps2_cfg.deband = !gpu_integrated;
    ps2_log("settings: graphics chosen for this %s: %s preset",
            integrated ? "integrated graphics chip" : "graphics card",
            integrated ? "Medium (2x)" : "High (3x)");
}

int ps2_settings_preset_matches(const ps2_settings *s) {
    for (int i = 0; i <= PS2_PRESET_ULTRA; i++) {
        const preset_def *p = &presets[i];
        if (s->internal_res == p->internal_res
            && s->tex_filter == p->tex_filter && s->anisotropy == p->anisotropy
            && s->deinterlace == p->deinterlace
            && s->fxaa == p->fxaa && s->scale_filter == p->scale_filter
            && fabsf(s->sharpen - p->sharpen) < 0.005f)
            return i;
    }
    return PS2_PRESET_CUSTOM;
}

void ps2_settings_defaults(ps2_settings *s) {
    memset(s, 0, sizeof *s);
    ps2_settings_apply_preset(s, PS2_PRESET_LOW);
    s->brightness = 0.0f;
    s->auto_continue = 1;
    s->last_save_file = -1;
    s->contrast = 1.0f;
    s->gamma = 1.0f;
    s->saturation = 1.0f;
    s->deband = 0;
    s->graphics_wait = 0;
    s->frames_ahead = 2;
    s->graphics_thread = 1;
    s->keep_skipped = 0;
    s->ordered_display = 0;
    s->small_date_copies = 0;
    s->skip_tex_decode = 0;
    s->ao = 1;
    s->ao_strength = 0.25f;
    s->texture_replacements = 1;
    s->texture_budget_mb = -1;   /* automatic, from the graphics card's memory */
    s->texture_max_scale = 4;
    s->record_seen_textures = 0;
    s->texture_pack_autoscan = 0;
    s->texture_panel_fix = 1;
    s->texture_ground_shade = 1;
    s->window_mode = PS2_WIN_WINDOWED;
    s->fullscreen_type = PS2_WIN_BORDERLESS;
    s->window_w = 1280;
    s->debug_views = 0;
    s->window_h = 896;
    s->aspect = PS2_ASPECT_AUTO;
    /* Release defaults: High (3x), borderless fullscreen, and normal debanding
     * except on integrated graphics. */
    ps2_settings_apply_preset(s, PS2_PRESET_HIGH);
    /* ...or Medium on integrated graphics: graphics_auto re-picks at each
     * start from the chip in use, until a graphics option is changed. */
    s->graphics_auto = 1;
    if (ps2_settings_auto_preset() >= 0)
        ps2_settings_apply_preset(s, ps2_settings_auto_preset());
    s->window_mode = PS2_WIN_BORDERLESS;
    s->deband = gpu_integrated <= 0;
    s->aspect_custom = 16.0f / 9.0f;
    s->hud_layout = PS2_HUD_CENTERED;
    s->present_mode = PS2_PRESENT_MAILBOX;
    s->ui_scale = 1.0f;
    s->block_input_in_menu = 1;
    s->debug_hotkeys = 0;
    s->pad_layout = PS2_LAYOUT_CLASSIC;
    s->game_169 = 1;
    s->movie_fill = 1;
    s->check_updates = 1;
    s->map_zoom_cycle = 1;
    s->map_zoom[0] = 128;
    s->map_zoom[1] = 255;
    s->mouse_flight = 0;
    s->mouse_sens = 0.6f;
    s->mouse_sens_y = 1.5f;
    s->mouse_return_roll = s->mouse_return_pitch = 1;
    s->mouse_centering = s->mouse_centering_y = 3.0f;
    s->mouse_yaw = 0.0f;
    s->mouse_invert = 1;
    ps2_settings_default_bindings(s, 1, 1);
    s->deadzone = 0.0f;
    s->axis_scale = 1.0f;
    s->button_deadzone = 0.0f;
    s->diagonal = 1;
}

void ps2_settings_reset_all(ps2_settings *s) {
    int custom[PS2_ACT_COUNT][PS2_BIND_SLOTS];
    const int saved = ps2_settings_has_custom_pad(s);
    memcpy(custom, s->pad_layout == PS2_LAYOUT_CUSTOM ? s->pad : s->pad_custom, sizeof custom);
    ps2_settings_defaults(s);
    memcpy(s->pad_custom, custom, sizeof custom);
    s->pad_custom_saved = saved;
}

/* The game as the PS2 showed and played it: everything this port adds to the
 * picture, sound, and play goes off.  Fixes stay, and so do the window,
 * presentation, control bindings, and menu choices. */
void ps2_settings_native(ps2_settings *s) {
    ps2_settings_apply_preset(s, PS2_PRESET_LOW);
    s->graphics_auto = 0;
    s->brightness = 0.0f;
    s->contrast = 1.0f;
    s->gamma = 1.0f;
    s->saturation = 1.0f;
    s->deband = 0;
    s->ao = 0;
    s->texture_replacements = 0;
    s->aspect = PS2_ASPECT_AUTO;
    s->integer_scale = 0;
    s->widescreen = 0;
    s->fov_extra = 0.0f;
    s->game_169 = 0;
    s->movie_fill = 0;
    s->post_stall = 0;
    s->auto_continue = 0;
    s->audio_output = 0;
    s->mouse_flight = 0;
    s->map_zoom_cycle = 0;
}

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : v > hi ? hi : v;
}
static int clampi(int v, int lo, int hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

void ps2_mouse_axis(float *neg, float *pos, float mouse) {
    /* Added to what the pad and keys hold, not put beside it: ps2_pad_stick lets
     * the positive half win outright, so a controller resting a hair off centre
     * would otherwise cancel the mouse going the other way. */
    if (mouse == 0.0f) return;
    float v = clampf(*pos - *neg + mouse, -1.0f, 1.0f);
    *neg = v < 0.0f ? -v : 0.0f;
    *pos = v > 0.0f ? v : 0.0f;
}

void ps2_mouse_yaw(const ps2_settings *s, float px, float *l2, float *r2) {
    /* The game's rudder follows the pressure on the button.  The last bit of the
     * spring's return is left out, so the button does not stay down. */
    float v = fabsf(px) * s->mouse_yaw;
    if (v < 0.05f) return;
    float *b = px < 0.0f ? l2 : r2;
    if (v > *b) *b = v > 1.0f ? 1.0f : v;
}

int ps2_map_zoom_pressure(const ps2_settings *s, int step) {
    int k = ((step % 3) + 3) % 3;          /* 0 standard: no press; 1 medium; 2 big */
    return k ? s->map_zoom[k - 1] : 0;
}

int ps2_map_zoom_update(ps2_map_zoom_state *z, unsigned flight, int square) {
    if (flight) {
        if (flight != z->flight) { z->flight = flight; z->step = 0; z->was = square; }
        if (square && !z->was) z->step = (z->step + 1) % 3;
    }
    z->was = square;
    return flight ? z->step : -1;
}

void ps2_mouse_stick_step(const ps2_settings *s, float *px, float *py, float dx, float dy, float dt) {
    /* A virtual stick with a spring: the mouse pushes it, and it springs back to centre
     * when the mouse stops.  Roll and pitch have their own gains, because the game answers
     * a pitch push more gently than a roll push, and their own springs. */
    float gx = 0.0025f * s->mouse_sens, gy = 0.0025f * s->mouse_sens_y;
    float t = dt > 0.0f ? dt : 0.0f;
    float keep_x = s->mouse_return_roll ? expf(-s->mouse_centering * t) : 1.0f;
    float keep_y = s->mouse_return_pitch ? expf(-s->mouse_centering_y * t) : 1.0f;
    *px = clampf((*px + dx * gx) * keep_x, -1.0f, 1.0f);
    *py = clampf((*py + dy * gy * (s->mouse_invert ? 1.0f : -1.0f)) * keep_y, -1.0f, 1.0f);
}

static void sanitize(ps2_settings *s) {
    s->internal_res = clampi(s->internal_res, 0, PS2_INTERNAL_RES_MAX);
    s->tex_filter = clampi(s->tex_filter, 0, 2);
    if (s->anisotropy != 0 && s->anisotropy != 2 && s->anisotropy != 4
        && s->anisotropy != 8 && s->anisotropy != 16)
        s->anisotropy = 0;
    s->deinterlace = s->deinterlace != 0;
    s->fxaa = s->fxaa != 0;
    s->sharpen = clampf(s->sharpen, 0.0f, 1.0f);
    s->deband = clampi(s->deband, 0, 2);
    s->graphics_wait = s->graphics_wait != 0;
    s->frames_ahead = clampi(s->frames_ahead, 1, 2);
    s->graphics_thread = s->graphics_thread != 0;
    s->keep_skipped = s->keep_skipped != 0;
    s->ordered_display = s->ordered_display != 0;
    s->scale_filter = clampi(s->scale_filter, 0, 2);
    s->brightness = clampf(s->brightness, -0.5f, 0.5f);
    s->contrast = clampf(s->contrast, 0.5f, 1.5f);
    s->gamma = clampf(s->gamma, 0.5f, 2.0f);
    s->saturation = clampf(s->saturation, 0.0f, 2.0f);
    s->small_date_copies = s->small_date_copies != 0;
    s->skip_tex_decode = s->skip_tex_decode != 0;
    s->ao = clampi(s->ao, 0, 2);
    s->ao_strength = clampf(s->ao_strength, 0.0f, 1.0f);
    s->texture_replacements = clampi(s->texture_replacements, 0, 1);
    s->texture_budget_mb = clampi(s->texture_budget_mb, -1, 16384);
    s->graphics_auto = s->graphics_auto != 0;
    s->texture_max_scale = clampi(s->texture_max_scale, 1, 4);
    s->record_seen_textures = clampi(s->record_seen_textures, 0, 1);
    s->texture_pack_autoscan = clampi(s->texture_pack_autoscan, 0, 1);
    s->texture_panel_fix = clampi(s->texture_panel_fix, 0, 2);
    s->texture_ground_shade = clampi(s->texture_ground_shade, 0, 1);
    s->debug_views = s->debug_views != 0;
    s->window_mode = clampi(s->window_mode, 0, 2);
    if (s->fullscreen_type != PS2_WIN_EXCLUSIVE) s->fullscreen_type = PS2_WIN_BORDERLESS;
    s->window_w = clampi(s->window_w, 320, 16384);
    s->window_h = clampi(s->window_h, 224, 16384);
    s->fs_w = clampi(s->fs_w, 0, 16384);
    s->fs_h = clampi(s->fs_h, 0, 16384);
    s->fs_hz = clampf(s->fs_hz, 0.0f, 1000.0f);
    s->aspect = clampi(s->aspect, 0, 4);
    s->aspect_custom = clampf(s->aspect_custom, 0.5f, 4.0f);
    s->integer_scale = s->integer_scale != 0;
    s->widescreen = s->widescreen != 0;
    s->hud_layout = clampi(s->hud_layout, 0, 1);
    s->fov_extra = clampf(s->fov_extra, 0.0f, 30.0f);
    s->post_stall = s->post_stall != 0;
    s->present_mode = clampi(s->present_mode, 0, 3);
    s->fps_limit = clampi(s->fps_limit, 0, 1000);
    if (s->interp_fps != -1)
        s->interp_fps = s->interp_fps < 61 ? 0 : clampi(s->interp_fps, 61, 1000);
    s->show_fps = s->show_fps != 0;
    s->auto_continue = s->auto_continue != 0;
    s->last_save_file = clampi(s->last_save_file, -1, 2);
    s->ui_scale = clampf(s->ui_scale, 0.5f, 3.0f);
    s->block_input_in_menu = s->block_input_in_menu != 0;
    s->debug_hotkeys = s->debug_hotkeys != 0;
    s->game_169 = s->game_169 != 0;
    s->movie_fill = s->movie_fill != 0;
    s->pad_layout = clampi(s->pad_layout, PS2_LAYOUT_CLASSIC, PS2_LAYOUT_CUSTOM);
    s->check_updates = s->check_updates != 0;
    s->mouse_flight = s->mouse_flight != 0;
    s->mouse_sens = clampf(s->mouse_sens, 0.1f, 4.0f);
    s->mouse_sens_y = clampf(s->mouse_sens_y, 0.1f, 6.0f);
    s->mouse_return_roll = s->mouse_return_roll != 0;
    s->mouse_return_pitch = s->mouse_return_pitch != 0;
    s->mouse_centering = clampf(s->mouse_centering, 0.0f, 10.0f);
    s->mouse_centering_y = clampf(s->mouse_centering_y, 0.0f, 10.0f);
    s->mouse_yaw = clampf(s->mouse_yaw, 0.0f, 1.0f);
    s->mouse_invert = s->mouse_invert != 0;
    s->map_zoom_cycle = s->map_zoom_cycle != 0;
    for (int i = 0; i < 2; i++) s->map_zoom[i] = clampi(s->map_zoom[i], 1, 255);
    for (int a = 0; a < PS2_ACT_COUNT; a++)
        for (int k = 0; k < PS2_BIND_SLOTS; k++) {
            int c = s->key[a][k];
            int mouse = (c > PS2_KEYBIND_MOUSE_BASE && c <= PS2_KEYBIND_MOUSE_BASE + 32)
                     || c == PS2_KEYBIND_WHEEL_UP || c == PS2_KEYBIND_WHEEL_DOWN;
            if (c < 0 || (c >= SDL_SCANCODE_COUNT && !mouse)) s->key[a][k] = 0;
            if (s->pad[a][k] < 0 || s->pad[a][k] > PS2_PADBIND_MAX) s->pad[a][k] = 0;
            if (s->pad_custom[a][k] < 0 || s->pad_custom[a][k] > PS2_PADBIND_MAX)
                s->pad_custom[a][k] = 0;
        }
    s->deadzone = clampf(s->deadzone, 0.0f, 1.0f);
    s->axis_scale = clampf(s->axis_scale, 0.01f, 2.0f);
    s->button_deadzone = clampf(s->button_deadzone, 0.0f, 1.0f);
    s->diagonal = s->diagonal != 0;
    s->invert[0] = clampi(s->invert[0], 0, 3);
    s->invert[1] = clampi(s->invert[1], 0, 3);
    s->audio_output = clampi(s->audio_output, 0, 1);
}

typedef struct {
    const char *section, *key;
    char type;
    size_t off;
    const char *comment;
} cfg_field;

#define FI(sec, k, m, c) { sec, k, 'i', offsetof(ps2_settings, m), c }
#define FF(sec, k, m, c) { sec, k, 'f', offsetof(ps2_settings, m), c }

static const cfg_field fields[] = {
    FI("graphics", "preset", preset, "0 low, 1 medium, 2 high, 3 ultra, 4 custom"),
    FI("graphics", "graphics_auto", graphics_auto,
       "1 pick the preset from the graphics chip at each start (High on a card with its own memory, Medium on integrated graphics); 0 keep the settings here"),
    FI("graphics", "internal_resolution", internal_res, "0 auto (cover the window), 1 native 640x448, 2..8 times that"),
    FI("graphics", "texture_filter", tex_filter, "0 as the game asks, 1 force nearest, 2 force bilinear"),
    FI("graphics", "anisotropy", anisotropy, "0 off, 2, 4, 8 or 16"),
    FI("graphics", "deinterlace", deinterlace, "1 weave the two fields into whole frames"),
    FI("graphics", "scale_filter", scale_filter, "0 nearest, 1 bilinear, 2 sharp bilinear"),
    FI("timing", "graphics_wait", graphics_wait, "experimental: 1 the end-of-frame graphics wait really waits"),
    FI("timing", "frames_ahead", frames_ahead, "fields the graphics thread may run behind: 1 or 2 (usual)"),
    FI("timing", "graphics_thread", graphics_thread, "1 separate graphics thread (usual); needs a restart"),
    FI("timing", "keep_skipped_drawing", keep_skipped, "experimental: 1 keeps skipped drawing; much slower under heavy load"),
    FI("timing", "ordered_display", ordered_display, "experimental: 1 shown buffer chosen in queue order"),
    FI("trial", "smaller_transparency_copies", small_date_copies, "1 copy only what each see-through draw needs"),
    FI("trial", "skip_repeated_texture_conversion", skip_tex_decode, "1 do not convert unchanged textures again"),
    FI("postfx", "fxaa", fxaa, "1 on"),
    FF("postfx", "sharpen", sharpen, "0..1"),
    FI("postfx", "deband", deband, "smooth colour steps in skies: 0 off, 1 normal, 2 strong"),
    FF("postfx", "brightness", brightness, "-0.5..0.5"),
    FF("postfx", "contrast", contrast, "0.5..1.5"),
    FF("postfx", "gamma", gamma, "0.5..2.0"),
    FF("postfx", "saturation", saturation, "0..2"),
    FI("postfx", "ambient_occlusion", ao, "experimental: 0 off, 1 on, 2 shading only"),
    FF("postfx", "ao_strength", ao_strength, "0..1"),
    FI("graphics", "texture_replacements", texture_replacements,
       "1 use the files in texture_replacements"),
    FI("graphics", "texture_budget_mb", texture_budget_mb,
       "memory for replacements larger than the original: -1 automatic (most of the graphics card's memory), 0 off, or 1..16384 MB"),
    FI("graphics", "texture_max_scale", texture_max_scale,
       "shrink larger replacements to this many times the original: 1, 2, or 4"),
    FI("graphics", "record_seen_textures", record_seen_textures,
       "1 list every replacement name the game uses in texture_replacements/_index"),
    FI("graphics", "texture_pack_autoscan", texture_pack_autoscan,
       "1 look for added, removed, or changed pack files every few seconds"),
    FI("graphics", "texture_panel_fix", texture_panel_fix,
       "pack's pause-menu and radar shade: 0 as the pack made it, 1 flat, 2 flat on the pause menu only"),
    FI("graphics", "texture_ground_shade", texture_ground_shade,
       "1 ground-pack tiles keep the game's own light, shadow, and colour, 0 as the pack made them"),
    FI("display", "window_mode", window_mode, "0 windowed, 1 borderless fullscreen, 2 exclusive fullscreen"),
    FI("display", "fullscreen_type", fullscreen_type, "what F11 enters: 1 borderless, 2 exclusive"),
    FI("display", "window_width", window_w, "windowed size in pixels"),
    FI("display", "window_height", window_h, ""),
    FI("display", "fullscreen_width", fs_w, "exclusive fullscreen; 0 = desktop resolution"),
    FI("display", "fullscreen_height", fs_h, ""),
    FF("display", "fullscreen_refresh", fs_hz, "Hz; 0 = desktop refresh rate"),
    FI("display", "aspect", aspect, "0 stretch to window, 1 auto (4:3; the window's shape with widescreen), 2 4:3, 3 16:9, 4 custom"),
    FF("display", "aspect_custom", aspect_custom, "width / height"),
    FI("display", "integer_scale", integer_scale, "1 whole-number scaling only"),
    FI("display", "widescreen", widescreen, "1 widen the 3D view to the picture's shape"),
    FI("display", "hud_layout", hud_layout, "with widescreen: 0 stretch the HUD with the picture, 1 keep it 4:3 in the centre"),
    FF("display", "fov_extra", fov_extra, "0..30 degrees added to the field of view in missions"),
    FI("display", "present_mode", present_mode, "0 mailbox, 1 vsync (fifo), 2 immediate, 3 adaptive vsync"),
    FI("display", "fps_limit", fps_limit, "0 off"),
    FI("display", "interp_fps", interp_fps, "0 off, -1 match the display; else the frame rate to interpolate the scene up to (61..1000)"),
    FI("display", "show_fps", show_fps, "1 on"),
    FI("game", "auto_continue", auto_continue, "1 load the latest save file at start-up, so Campaign offers Continue"),
    FI("game", "last_save_file", last_save_file, "the file last saved or loaded (0..2, -1 none yet)"),
    FF("display", "menu_scale", ui_scale, "0.5..3"),
    FI("input", "mouse_flight", mouse_flight, "1 mouse movement pushes the left stick (pitch and roll)"),
    FF("input", "mouse_roll_sensitivity", mouse_sens, "0.1..4 roll (mouse left and right); 1 is about 400 pixels for full deflection"),
    FF("input", "mouse_pitch_sensitivity", mouse_sens_y, "0.1..6 pitch (mouse towards and away)"),
    FI("input", "mouse_roll_return", mouse_return_roll, "1 the stick springs back to centre in roll"),
    FF("input", "mouse_roll_return_speed", mouse_centering, "0..10 per second"),
    FI("input", "mouse_pitch_return", mouse_return_pitch, "1 the stick springs back to centre in pitch"),
    FF("input", "mouse_pitch_return_speed", mouse_centering_y, "0..10 per second"),
    FF("input", "mouse_yaw", mouse_yaw, "0..1 how much mouse left and right also yaws (L2 and R2); 0 roll only"),
    FI("input", "map_zoom_cycle", map_zoom_cycle, "1 each Square press steps the map zoom: standard (Square off), medium, big; 0 Square is a plain button"),
    FI("input", "map_zoom_medium", map_zoom[0], "1..255 Square pressure held for the medium map zoom"),
    FI("input", "map_zoom_big", map_zoom[1], "1..255 Square pressure held for the big map zoom"),
    FI("input", "mouse_invert_pitch", mouse_invert, "1 mouse towards you raises the nose, 0 mouse away raises it"),
    FI("game", "post_stall", post_stall, "1 cobra and kulbit: below 550 km/h hold L1+R1 and pull back"),
    FI("input", "debug_views", debug_views, "1 F2 and F3 cycle the debugging depth views"),
    FI("input", "block_game_input_in_menu", block_input_in_menu, "1 on"),
    FI("input", "debug_hotkeys", debug_hotkeys,
       "1 diagnostic capture buttons: F5 scene capture, F6 graphics recording, F7 draw trace, F8 state capture, F9 frame capture, F10 counters"),
    FI("display", "game_16_9", game_169, "1 keep the game's own screen option on 16:9; 0 leave it to the game's options menu"),
    FI("display", "cutscene_fill", movie_fill, "1 story cutscenes fill the 16:9 screen (crops about 5% at each side)"),
    FI("input", "controller_layout", pad_layout,
       "0 classic (PS2), 1 modern (L1/L2, R1/R2, Square/Select swapped), 2 custom; change it in the F4 menu"),
    FI("general", "check_for_updates", check_updates, "1 ask GitHub at start whether a newer release exists (nothing is downloaded)"),
    FF("analog", "deadzone", deadzone, "controller sticks, 0..1"),
    FF("analog", "axis_scale", axis_scale, "controller stick sensitivity, 0.01..2"),
    FI("analog", "diagonal_correction", diagonal, "1: stretch the stick's circle to a square"),
    FF("analog", "button_deadzone", button_deadzone, "triggers and sticks bound to buttons, 0..1"),
    FI("analog", "invert_left", invert[0], "0 none, 1 left/right, 2 up/down, 3 both"),
    FI("analog", "invert_right", invert[1], "0 none, 1 left/right, 2 up/down, 3 both"),
    FI("audio", "output", audio_output,
       "0 stereo, 1 5.1 surround upmixed from the stereo mix (only when the sound device has 6 or more channels)"),
};

/* -1: not set by the environment */
static int timing_env(int which) {
    static int cached[PS2_T_COUNT], done;
    if (!done) {
        const char *w = getenv("PS2_SYNC_WAIT"), *a = getenv("PS2_ASYNC_FIELDS");
        const char *t = getenv("PS2_ASYNC_GFX"), *k = getenv("PS2_DROP_LISTS");
        const char *o = getenv("PS2_DISPFB_ORDERED");
        cached[PS2_T_WAIT] = w && *w ? *w == '1' : -1;
        cached[PS2_T_AHEAD] = a && atoi(a) >= 1 && atoi(a) <= 8 ? atoi(a) : -1;
        cached[PS2_T_THREAD] = t && *t ? *t != '0' : -1;
        cached[PS2_T_KEEP] = k && *k ? *k == '0' : -1;
        cached[PS2_T_ORDERED] = o && *o ? *o == '1' : -1;
        __atomic_store_n(&done, 1, __ATOMIC_RELEASE);
    }
    return cached[which];
}

int ps2_timing_forced(int which) { return timing_env(which) >= 0; }

int ps2_timing(int which) {
    int e = timing_env(which);
    if (e >= 0) return e;
    switch (which) {
    case PS2_T_WAIT:    return ps2_cfg.graphics_wait;
    case PS2_T_AHEAD:   return ps2_cfg.frames_ahead;
    case PS2_T_THREAD:  return ps2_cfg.graphics_thread;
    case PS2_T_KEEP:    return ps2_cfg.keep_skipped;
    default:            return ps2_cfg.ordered_display;
    }
}

void ps2_timing_poll(unsigned long long field) {
    static int last[PS2_T_COUNT], first = 1;
    static long every = -1;
    int now[PS2_T_COUNT], i, differs = first;
    if (every < 0) {   /* PS2_TIMING_CYCLE=<fields>: switch options, for tests */
        const char *e = getenv("PS2_TIMING_CYCLE");
        every = e ? strtol(e, NULL, 0) : 0;
    }
    if (every > 0 && field % (unsigned long long)every == 0) {
        unsigned step = (unsigned)(field / (unsigned long long)every);
        ps2_cfg.graphics_wait = step & 1u;
        ps2_cfg.frames_ahead = (step & 2u) ? 1 : 2;
        ps2_cfg.keep_skipped = (step >> 2) & 1u;
        ps2_cfg.ordered_display = (step >> 3) & 1u;
    }
    for (i = 0; i < PS2_T_COUNT; i++) {
        now[i] = ps2_timing(i);
        if (now[i] != last[i]) differs = 1;
        last[i] = now[i];
    }
    if (!differs) return;
    first = 0;
    {   char clock[16];
        time_t t = time(NULL);
        strftime(clock, sizeof clock, "%H:%M:%S", localtime(&t));
        ps2_log("timing: at %s, field %llu: graphics wait %s, frames ahead %d, graphics "
                "thread setting %s, skipped drawing %s, display order %s", clock, field,
                now[PS2_T_WAIT] ? "on" : "off", now[PS2_T_AHEAD],
                now[PS2_T_THREAD] ? "on" : "off", now[PS2_T_KEEP] ? "kept" : "discarded",
                now[PS2_T_ORDERED] ? "in queue order" : "newest");
    }
}

/* -1: not set by the environment */
static int trial_env(int which) {
    static int cached[PS2_X_COUNT], done;
    if (!__atomic_load_n(&done, __ATOMIC_ACQUIRE)) {
        const char *d = getenv("PS2_DATE_RECT"), *t = getenv("PS2_TEX_SKIP");
        cached[PS2_X_DATE] = d && *d ? atoi(d) != 0 : -1;
        cached[PS2_X_TEXSKIP] = t && *t ? *t != '0' : -1;
        __atomic_store_n(&done, 1, __ATOMIC_RELEASE);
    }
    return cached[which];
}

int ps2_trial_forced(int which) { return trial_env(which) >= 0; }

int ps2_trial(int which) {
    int e = trial_env(which);
    if (e >= 0) return e;
    switch (which) {
    case PS2_X_DATE:    return ps2_cfg.small_date_copies;
    case PS2_X_TEXSKIP: return ps2_cfg.skip_tex_decode;
    default:            return 0;
    }
}

void ps2_trial_poll(unsigned long long field) {
    static int last[PS2_X_COUNT], first = 1;
    static long every = -1;
    int now[PS2_X_COUNT], i, differs = first;
    if (every < 0) {   /* PS2_TRIAL_CYCLE=<fields>: switch options, for tests */
        const char *e = getenv("PS2_TRIAL_CYCLE");
        every = e ? strtol(e, NULL, 0) : 0;
    }
    if (every > 0) {
        unsigned step = (unsigned)(field / (unsigned long long)every);
        ps2_cfg.small_date_copies = step & 1u;
        ps2_cfg.skip_tex_decode = (step >> 1) & 1u;
    }
    for (i = 0; i < PS2_X_COUNT; i++) {
        now[i] = ps2_trial(i);
        if (now[i] != last[i]) differs = 1;
        last[i] = now[i];
    }
    if (!differs) return;
    first = 0;
    {   char clock[16];
        time_t t = time(NULL);
        strftime(clock, sizeof clock, "%H:%M:%S", localtime(&t));
        ps2_log("trial: at %s, field %llu: smaller transparency copies %s, skip repeated "
                "texture conversion %s", clock, field,
                now[PS2_X_DATE] ? "on" : "off", now[PS2_X_TEXSKIP] ? "on" : "off");
    }
}

void ps2_settings_disable_file(void) {
    const char *e = getenv("PS2_SETTINGS_FILE");
    cfg_file_disabled = !(e && *e);
}

const char *ps2_settings_path(void) {
    if (!cfg_path[0]) {
        const char *e = getenv("PS2_SETTINGS_FILE");
        const char *base = SDL_GetBasePath();
        if (e && *e) snprintf(cfg_path, sizeof cfg_path, "%s", e);
        else snprintf(cfg_path, sizeof cfg_path, "%sac5_settings.ini", base ? base : "");
    }
    return cfg_path;
}

static char *trim(char *p) {
    char *e;
    while (*p == ' ' || *p == '\t') p++;
    e = p + strlen(p);
    while (e > p && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n'))
        *--e = 0;
    return p;
}

static void log_summary(const char *source) {
    static const char *const presets_n[] = { "low", "medium", "high", "ultra", "custom" };
    static const char *const win_n[] = { "windowed", "borderless", "exclusive" };
    static const char *const present_n[] = { "mailbox", "fifo", "immediate", "fifo-relaxed" };
    ps2_log("settings: %s -- preset %s, internal resolution %s%d, texture filter %d, "
            "anisotropy %d, %s %dx%d, aspect %d, widescreen %d, present %s, fps limit %d",
            source, presets_n[ps2_cfg.preset], ps2_cfg.internal_res ? "" : "auto ",
            ps2_cfg.internal_res, ps2_cfg.tex_filter, ps2_cfg.anisotropy,
            win_n[ps2_cfg.window_mode], ps2_cfg.window_w, ps2_cfg.window_h, ps2_cfg.aspect,
            ps2_cfg.widescreen, present_n[ps2_cfg.present_mode], ps2_cfg.fps_limit);
}

void ps2_settings_load(void) {
    char line[1200], section[64] = "";
    FILE *f;
    ps2_settings_defaults(&ps2_cfg);
    if (cfg_file_disabled) return;
    f = fopen(ps2_settings_path(), "r");
    if (!f) {
        log_summary("no settings file, defaults");
        return;
    }
    ps2_cfg.graphics_auto = 0;        /* a file without the key keeps its graphics */
    while (fgets(line, sizeof line, f)) {
        char *p, *eq, *key, *val, *c;
        if (strcmp(section, "paths") != 0) {
            c = strpbrk(line, ";#");
            if (c) *c = 0;
        }
        p = trim(line);
        if (!*p) continue;
        if (*p == ';' || *p == '#') continue;
        if (*p == '[') {
            char *e = strchr(p, ']');
            if (e) { *e = 0; snprintf(section, sizeof section, "%s", p + 1); }
            continue;
        }
        eq = strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        key = trim(p);
        val = trim(eq + 1);
        if (!strcmp(section, "paths")) {
            if (!strcmp(key, "disc"))
                snprintf(ps2_cfg.disc_path, sizeof ps2_cfg.disc_path, "%s", val);
            continue;
        }
        if (!strcmp(section, "keyboard") || !strcmp(section, "controller")
            || !strcmp(section, "controller_custom")) {
            int act, a = 0, b = 0, *slot;
            for (act = 0; act < PS2_ACT_COUNT; act++)
                if (!strcmp(key, act_keys[act])) break;
            if (section[0] == 'k')
                slot = act < PS2_ACT_COUNT ? ps2_cfg.key[act] : NULL;
            else if (!strcmp(section, "controller_custom"))
                slot = act < PS2_ACT_COUNT ? ps2_cfg.pad_custom[act] : NULL;
            else
                slot = act < PS2_ACT_COUNT ? ps2_cfg.pad[act] : NULL;
            if (!slot || sscanf(val, "%d %d", &a, &b) < 1) continue;
            slot[0] = a;
            slot[1] = b;
            if (!strcmp(section, "controller_custom")) ps2_cfg.pad_custom_saved = 1;
            continue;
        }
        if (!strcmp(section, "analog")) {
            static const char *const old_invert[4] = {
                "left_invert_x", "left_invert_y", "right_invert_x", "right_invert_y",
            };
            int i = 0;
            while (i < 4 && strcmp(key, old_invert[i])) i++;
            if (i < 4) {
                if (atoi(val)) ps2_cfg.invert[i / 2] |= 1 << (i % 2);
                continue;
            }
        }
        for (size_t i = 0; i < sizeof fields / sizeof fields[0]; i++) {
            if (strcmp(fields[i].section, section) || strcmp(fields[i].key, key)) continue;
            if (fields[i].type == 'i') *(int *)((char *)&ps2_cfg + fields[i].off) = atoi(val);
            else *(float *)((char *)&ps2_cfg + fields[i].off) = strtof(val, NULL);
            break;
        }
    }
    fclose(f);
    sanitize(&ps2_cfg);
    detect_pad_layout(&ps2_cfg);
    ps2_cfg.preset = ps2_settings_preset_matches(&ps2_cfg);
    ps2_log("settings: loaded %s", ps2_settings_path());
    log_summary("in use");
}

void ps2_settings_save(void) {
    char tmp[1100];
    const char *path;
    const char *last = "";
    FILE *f;
    if (cfg_file_disabled) return;
    atomic_store(&cfg_save_pending, 0);
    /* A graphics option changed by hand ends the automatic choice. */
    if (ps2_cfg.graphics_auto && ps2_settings_auto_preset() >= 0
        && (ps2_settings_preset_matches(&ps2_cfg) != ps2_settings_auto_preset()
            || ps2_cfg.deband != !gpu_integrated))
        ps2_cfg.graphics_auto = 0;
    path = ps2_settings_path();
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    f = fopen(tmp, "w");
    if (!f) { ps2_log("settings: cannot write %s", tmp); return; }
    fprintf(f, "# Ace Combat 5 recompiled -- settings.\n"
               "# Written by the in-game menu (F4).  Hand edits are kept as long as\n"
               "# each line stays key = value; unknown keys are ignored.\n");
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; i++) {
        const cfg_field *fd = &fields[i];
        char val[32];
        if (strcmp(last, fd->section)) {
            fprintf(f, "\n[%s]\n", fd->section);
            last = fd->section;
        }
        if (fd->type == 'i') snprintf(val, sizeof val, "%d", *(int *)((char *)&ps2_cfg + fd->off));
        else snprintf(val, sizeof val, "%.6f", (double)*(float *)((char *)&ps2_cfg + fd->off));
        if (fd->comment[0]) fprintf(f, "%-26s = %-10s ; %s\n", fd->key, val, fd->comment);
        else fprintf(f, "%-26s = %s\n", fd->key, val);
    }
    fprintf(f, "\n[keyboard]\n; action = primary secondary, as SDL scancodes, or 4096 + 1..32 for "
               "mouse buttons, 4352/4353 wheel up/down (0 = unbound)\n");
    for (int a = 0; a < PS2_ACT_COUNT; a++)
        fprintf(f, "%-26s = %3d %3d    ; %s, %s\n", act_keys[a], ps2_cfg.key[a][0],
                ps2_cfg.key[a][1], ps2_key_name(ps2_cfg.key[a][0]),
                ps2_key_name(ps2_cfg.key[a][1]));
    fprintf(f, "\n[controller]\n; action = primary secondary: 1 + SDL button, 256 | axis << 1 | positive, or 512 | hat << 2 | dir\n");
    for (int a = 0; a < PS2_ACT_COUNT; a++)
        fprintf(f, "%-26s = %3d %3d    ; %s, %s\n", act_keys[a], ps2_cfg.pad[a][0],
                ps2_cfg.pad[a][1], ps2_padbind_name(ps2_cfg.pad[a][0]),
                ps2_padbind_name(ps2_cfg.pad[a][1]));
    {
        if (ps2_cfg.pad_custom_saved) {
            fprintf(f, "\n[controller_custom]\n; your Custom layout, kept while Classic or Modern is on\n");
            for (int a = 0; a < PS2_ACT_COUNT; a++)
                fprintf(f, "%-26s = %3d %3d\n", act_keys[a], ps2_cfg.pad_custom[a][0],
                        ps2_cfg.pad_custom[a][1]);
        }
    }
    if (ps2_cfg.disc_path[0]) {
        fprintf(f, "\n[paths]\n%-26s = %s\n", "disc", ps2_cfg.disc_path);
    }
    if (fclose(f) != 0) { ps2_log("settings: write to %s failed", tmp); return; }
    remove(path);
    if (rename(tmp, path) != 0) ps2_log("settings: cannot replace %s", path);
}

int ps2_settings_save_pending(void) { return atomic_load(&cfg_save_pending); }

void ps2_settings_touch(int dirty) {
    if (dirty & PS2_CFG_SAVE) atomic_store(&cfg_save_pending, 1);
    atomic_fetch_or(&cfg_dirty, dirty);
}

int ps2_settings_take_dirty(void) { return atomic_exchange(&cfg_dirty, 0); }

/* The camera's projection distances (pixels): two pairs, of which the 16:9
 * patch rewrites the first.  A shorter distance is a wider view. */
#define CAM_N 4
static const u32 cam_addr[CAM_N] = { 0x00440828u, 0x0044082Cu, 0x00440830u, 0x00440834u };
static const u32 cam_orig[CAM_N] = { 0x440315C2u, 0x441013D7u, 0x440ED0A3u, 0x441CF7AEu };
static const u32 cam_wide[2] = { 0x43D638F3u, 0x43EB7385u };

/* The factor on a projection distance that adds `extra` degrees to the game's
 * own horizontal view (320 pixels of half width at cam_orig[0]). */
static float fov_scale(float extra) {
    float dist;
    memcpy(&dist, &cam_orig[0], 4);
    float half = atanf(320.0f / dist);
    return tanf(half) / tanf(half + extra * 0.5f * 0.0174532925f);
}

/* The game keeps its screen option in bit 0 of the byte this word points at. */
#define AC5_SCREEN_PTR 0x004432ACu

static u32 screen_byte(void) {
    u32 p = ps2_ram ? ps2_r32(AC5_SCREEN_PTR) : 0u;
    return p >= 0x00100000u && p < 0x02000000u ? p : 0u;
}

int ps2_game_is_169(void) {
    u32 p = screen_byte();
    return p && (ps2_r8(p) & 1u);
}

/* The game's own Sound option: a byte of the block its options pointer names,
 * 0 monaural, 1 stereo, 2 surround.  While 5.1 is selected here it is held at
 * surround; turning 5.1 off puts the earlier choice back. */
#define AC5_OPTIONS_PTR  0x004432ACu
#define AC5_SOUND_OFFSET 0x11u
static void follow_sound_option(void) {
    static int held;
    static u8 before = 1;
    u32 block = ps2_r32(AC5_OPTIONS_PTR);
    if (block < 0x00100000u || block >= 0x02000000u - AC5_SOUND_OFFSET) return;
    u8 cur = ps2_r8(block + AC5_SOUND_OFFSET);
    if (cur > 2u) return;
    if (ps2_cfg.audio_output == 1) {
        if (!held) before = cur;
        held = 1;
        if (cur != 2u) {
            ps2_w8(block + AC5_SOUND_OFFSET, 2u);
            ps2_log("settings: the game's Sound option set to Surround");
        }
    } else if (held) {
        held = 0;
        if (cur == 2u && before != 2u) {
            ps2_w8(block + AC5_SOUND_OFFSET, before);
            ps2_log("settings: the game's Sound option put back");
        }
    }
}

/* Set from the menu's thread, done at the next field. */
static volatile int want_43;
void ps2_settings_game_to_43(void) { want_43 = 1; }

void ps2_settings_apply_game_patches(void) {
    static int logged = -1;
    static float logged_fov;
    static u32 wrote[CAM_N];
    if (!ps2_ram) return;
    follow_sound_option();
    /* The widescreen patch widens the view itself and expects the game in 4:3;
     * with the game's own 16:9 as well, the picture is squeezed.  While the patch
     * is on the game's option is held at 4:3, and put back afterwards. */
    u32 screen = screen_byte();
    if (screen) {
        static int held;
        u8 cur = ps2_r8(screen);
        if (want_43) {       /* once: the game's options menu decides after this */
            want_43 = 0;
            held = 0;
            cur &= (u8)~1u;
            ps2_w8(screen, cur);
        }
        if (ps2_cfg.widescreen) {
            if (cur & 1u) { held = 1; ps2_w8(screen, (u8)(cur & ~1u)); }
        } else if ((ps2_cfg.game_169 || held) && !(cur & 1u)) {
            held = 0;
            ps2_w8(screen, (u8)(cur | 1u));
        }
    }
    float extra = ps2_cfg.fov_extra;
    float scale = extra > 0.0f ? fov_scale(extra) : 1.0f;
    for (int i = 0; i < CAM_N; i++) {
        u32 cur = ps2_r32(cam_addr[i]);
        /* only a value the game shipped with, or one written here */
        if (cur != cam_orig[i] && !(i < 2 && cur == cam_wide[i])
            && !(wrote[i] && cur == wrote[i]))
            continue;
        u32 want = i < 2 && ps2_cfg.widescreen ? cam_wide[i] : cam_orig[i];
        if (scale != 1.0f) {
            float dist;
            memcpy(&dist, &want, 4);
            dist *= scale;
            memcpy(&want, &dist, 4);
        }
        wrote[i] = want;
        if (cur != want) ps2_w32(cam_addr[i], want);
    }
    if (logged != ps2_cfg.widescreen) {
        logged = ps2_cfg.widescreen;
        ps2_log("settings: widescreen patch %s", logged ? "on" : "off");
    }
    if (logged_fov != extra) {
        logged_fov = extra;
        ps2_log("settings: field of view +%.0f degrees", (double)extra);
    }
}

float ps2_pad_axis_value(int raw, int positive) {
    float v = (float)raw / (raw < 0 ? 32768.0f : 32767.0f);
    return clampf(positive ? v : -v, 0.0f, 1.0f);
}

static unsigned char stick_byte(float f) {
    float b = f < 0.0f ? 127.0f + f * 127.0f : 127.0f + f * 128.0f;
    return (unsigned char)clampf(b + 0.5f, 0.0f, 255.0f);
}

void ps2_pad_stick(float deadzone, float axis_scale, int diagonal, int invert, const float pad[4],
                   const float other[4], unsigned char *x, unsigned char *y) {
    float fx = pad[3] - pad[2], fy = pad[1] - pad[0], r = sqrtf(fx * fx + fy * fy);
    float s = r > deadzone && deadzone < 1.0f
            ? (r - deadzone) / (1.0f - deadzone) / r * axis_scale : 0.0f;
    fx *= s;
    fy *= s;
    if (diagonal && s > 0.0f) {
        float m = fmaxf(fabsf(fx), fabsf(fy)), mag = fminf(sqrtf(fx * fx + fy * fy), 1.0f);
        fx = fx / m * mag;
        fy = fy / m * mag;
    }
    fx = clampf(invert & 1 ? -fx : fx, -1.0f, 1.0f);
    fy = clampf(invert & 2 ? -fy : fy, -1.0f, 1.0f);
    if (other) {
        float ox = other[3] - other[2];
        float oy = other[1] - other[0];
        if (fabsf(ox) > fabsf(fx)) fx = ox;
        if (fabsf(oy) > fabsf(fy)) fy = oy;
    }
    *x = stick_byte(clampf(fx, -1.0f, 1.0f));
    *y = stick_byte(clampf(fy, -1.0f, 1.0f));
}

int ps2_pad_trigger(float button_deadzone, float value, unsigned char *pressure) {
    float s = clampf(value, 0.0f, 1.0f);
    float d = button_deadzone > 0.0f && s < button_deadzone ? 0.0f : s;
    *pressure = (unsigned char)(d * 255.0f);
    return d > 0.0f;
}

int ps2_pad_button(float button_deadzone, float value) {
    return (value < button_deadzone ? 0.0f : value) > 0.0f;
}
