#ifndef PS2_SETTINGS_H
#define PS2_SETTINGS_H

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PS2_ACT_SELECT = 0, PS2_ACT_L3, PS2_ACT_R3, PS2_ACT_START,
    PS2_ACT_UP, PS2_ACT_RIGHT, PS2_ACT_DOWN, PS2_ACT_LEFT,
    PS2_ACT_L2, PS2_ACT_R2, PS2_ACT_L1, PS2_ACT_R1,
    PS2_ACT_TRIANGLE, PS2_ACT_CIRCLE, PS2_ACT_CROSS, PS2_ACT_SQUARE,
    PS2_ACT_LS_UP, PS2_ACT_LS_DOWN, PS2_ACT_LS_LEFT, PS2_ACT_LS_RIGHT,
    PS2_ACT_RS_UP, PS2_ACT_RS_DOWN, PS2_ACT_RS_LEFT, PS2_ACT_RS_RIGHT,
    PS2_ACT_COUNT
};
#define PS2_ACT_BUTTONS 16
#define PS2_BIND_SLOTS  2

/* Keyboard binding codes: an SDL scancode, or a mouse button or wheel notch. */
#define PS2_KEYBIND_MOUSE_BASE    0x1000
#define PS2_KEYBIND_MOUSE(b)      (PS2_KEYBIND_MOUSE_BASE + (b))   /* SDL button 1..32 */
#define PS2_KEYBIND_WHEEL_UP      0x1100
#define PS2_KEYBIND_WHEEL_DOWN    0x1101
#define PS2_PADBIND_AXIS          0x100
#define PS2_PADBIND_HAT           0x200
#define PS2_PADBIND_BUTTON(b)     ((int)(b) + 1)
#define PS2_PADBIND_AXISDIR(a, p) (PS2_PADBIND_AXIS | ((int)(a) << 1) | ((p) ? 1 : 0))
#define PS2_PADBIND_HATDIR(h, d)  (PS2_PADBIND_HAT | (((int)(h) & 0x3F) << 2) | ((int)(d) & 3))
#define PS2_PADBIND_MAX           0x2FF

enum { PS2_PRESET_LOW, PS2_PRESET_MEDIUM, PS2_PRESET_HIGH, PS2_PRESET_ULTRA,
       PS2_PRESET_CUSTOM };
enum { PS2_TEXFILTER_GAME, PS2_TEXFILTER_NEAREST, PS2_TEXFILTER_BILINEAR };
enum { PS2_SCALE_NEAREST, PS2_SCALE_BILINEAR, PS2_SCALE_SHARP };
enum { PS2_WIN_WINDOWED, PS2_WIN_BORDERLESS, PS2_WIN_EXCLUSIVE };
enum { PS2_ASPECT_STRETCH, PS2_ASPECT_AUTO, PS2_ASPECT_4_3, PS2_ASPECT_16_9,
       PS2_ASPECT_CUSTOM };
enum { PS2_PRESENT_MAILBOX, PS2_PRESENT_FIFO, PS2_PRESENT_IMMEDIATE,
       PS2_PRESENT_FIFO_RELAXED };
enum { PS2_HUD_STRETCHED, PS2_HUD_CENTERED };
enum { PS2_LAYOUT_CLASSIC, PS2_LAYOUT_MODERN, PS2_LAYOUT_CUSTOM };
#define PS2_INTERNAL_RES_MAX 8

typedef struct ps2_settings {
    int   preset;
    int   graphics_auto;   /* preset picked from the graphics card at each start */
    int   internal_res;
    int   tex_filter;
    int   anisotropy;
    int   deinterlace;
    int   fxaa;
    float sharpen;
    int   deband;        /* final picture: 0 off, 1 normal, 2 strong */
    /* [timing]: experiments; the defaults are the long-standing behaviour */
    int   graphics_wait;     /* sceGsSyncPath waits for the graphics thread */
    int   frames_ahead;      /* fields the graphics thread may run behind: 1 or 2 */
    int   graphics_thread;   /* separate graphics thread; read at start only */
    int   keep_skipped;      /* keep the draws of fields the renderer misses */
    int   ordered_display;   /* shown buffer chosen in graphics-queue order */
    /* [trial]: newer options, all off by default (docs/EFFICIENCY_INTEGRATION.md) */
    int   small_date_copies; /* destination-alpha copies cover only the draw */
    int   skip_tex_decode;   /* skip a texture conversion whose input is unchanged */
    int   ao;            /* 0 off, 1 on, 2 shading only (AC Zero experiment) */
    float ao_strength;   /* the most a pixel is darkened, 0..1 */
    int   texture_replacements;   /* use files in texture_replacements */
    int   texture_budget_mb;      /* GPU memory for larger replacements */
    int   texture_max_scale;      /* largest side, times the original's */
    int   record_seen_textures;   /* write _index/<id>_seen.csv (ps2_texseen.h) */
    int   texture_pack_autoscan;  /* look for changed packs every few seconds */
    int   texture_panel_fix;      /* pack's pause-menu and radar shade: 0 as made,
                                     1 flat, 2 flat on the pause menu only */
    int   texture_ground_shade;   /* ground tiles keep the game's light and colour */
    int   scale_filter;
    int   debug_views;   /* 1: F2 and F3 cycle the depth views */
    float brightness;
    float contrast;
    float gamma;
    float saturation;
    int   window_mode;
    int   fullscreen_type;
    int   window_w, window_h;
    int   fs_w, fs_h;
    float fs_hz;
    int   aspect;
    float aspect_custom;
    int   integer_scale;
    int   widescreen;
    int   hud_layout;
    float fov_extra;          /* degrees added to the view in missions */
    int   post_stall;         /* cobra and kulbit */
    int   present_mode;
    int   fps_limit;
    int   auto_continue;          /* load the latest save file at start-up */
    int   last_save_file;         /* 0..2, or -1 before any save or load */
    int   interp_fps;    /* 0 off, -1 the display's rate, else frames a second */
    int   show_fps;
    float ui_scale;
    int   block_input_in_menu;
    int   debug_hotkeys; /* 1: F5-F10 diagnostic capture buttons work */
    int   pad_layout;    /* PS2_LAYOUT_*: which set the pad bindings are */
    int   game_169;      /* 1: keep the game's own screen option on 16:9 */
    int   movie_fill;    /* 1: story cutscenes fill the 16:9 frame */
    int   check_updates; /* ask GitHub at start whether a newer release exists */
    int   map_zoom_cycle;    /* 1: each Square press steps the map zoom: standard (no press), medium, big */
    int   map_zoom[2];       /* the Square pressure (1..255) held for medium and for big */
    int   mouse_flight;      /* 1: mouse movement pushes the left stick */
    float mouse_sens;        /* roll (mouse left and right) */
    float mouse_sens_y;      /* pitch (mouse towards and away) */
    int   mouse_return_roll; /* 1: the stick springs back to centre in roll */
    int   mouse_return_pitch;/* 1: and in pitch */
    float mouse_centering;   /* roll: per second the stick springs back */
    float mouse_centering_y; /* pitch */
    float mouse_yaw;         /* 0..1: how much sideways movement also yaws; 0 = roll only */
    int   mouse_invert;      /* 1 (default): mouse towards you raises the nose, as a stick does */
    int   key[PS2_ACT_COUNT][PS2_BIND_SLOTS];
    int   pad[PS2_ACT_COUNT][PS2_BIND_SLOTS];
    int   pad_custom[PS2_ACT_COUNT][PS2_BIND_SLOTS];   /* kept while another layout is on */
    int   pad_custom_saved;   /* a Custom set exists, even one with every row cleared */
    float deadzone;
    float axis_scale;
    float button_deadzone;
    int   diagonal;
    int   invert[2];
    int   audio_output;  /* 0 stereo, 1 5.1 upmix when the device has 6+ channels */
    char  disc_path[1024];
} ps2_settings;

extern ps2_settings ps2_cfg;

/* The timing options in force.  An environment variable, as set by a launch
 * file or a test, wins over the setting; *_forced says so. */
enum { PS2_T_WAIT, PS2_T_AHEAD, PS2_T_THREAD, PS2_T_KEEP, PS2_T_ORDERED, PS2_T_COUNT };
int  ps2_timing(int which);
int  ps2_timing_forced(int which);
/* Once a field, from the graphics thread: log any change. */
void ps2_timing_poll(unsigned long long field);

/* The trial options in force, under the same rule: PS2_DATE_RECT, PS2_TEX_SKIP
 * win over the setting.  All can change while
 * playing. */
enum { PS2_X_DATE, PS2_X_TEXSKIP, PS2_X_COUNT };
int  ps2_trial(int which);
int  ps2_trial_forced(int which);
/* Once a field, beside ps2_timing_poll: log any change. */
void ps2_trial_poll(unsigned long long field);

enum { PS2_CFG_SWAPCHAIN = 1, PS2_CFG_WINDOW = 2, PS2_CFG_SAMPLER = 4,
       PS2_CFG_FPS = 8, PS2_CFG_SAVE = 16 };

void ps2_settings_defaults(ps2_settings *s);
void ps2_settings_native(ps2_settings *s);
/* One step of the mouse "stick": dx, dy in pixels, dt in seconds; px, py stay in -1..1. */
int   ps2_map_zoom_pressure(const ps2_settings *s, int step);
/* The step after this poll: a new flight starts at standard, and only presses made
 * while flying count.  `flight` is 0 when not flying. */
typedef struct { int step, was; unsigned flight; } ps2_map_zoom_state;
int   ps2_map_zoom_update(ps2_map_zoom_state *z, unsigned flight, int square);
void ps2_mouse_stick_step(const ps2_settings *s, float *px, float *py, float dx, float dy, float dt);
/* Adds the mouse stick (-1..1) to one stick axis held as its two halves, 0..1. */
void ps2_mouse_axis(float *neg, float *pos, float mouse);
/* Presses the game's yaw button on the mouse stick's side (L2 left, R2 right),
 * by how far the stick is over. */
void ps2_mouse_yaw(const ps2_settings *s, float px, float *l2, float *r2);
void ps2_settings_game_to_43(void);   /* put the game's screen option on 4:3, once */
void ps2_settings_default_bindings(ps2_settings *s, int keyboard, int pad);
void ps2_settings_apply_preset(ps2_settings *s, int preset);
/* Swaps L1/L2, R1/R2, and Square/Select on the pad. Does nothing when
 * s->pad_layout is that layout already. */
void ps2_settings_set_pad_layout(ps2_settings *s, int layout);
int  ps2_settings_pad_locked(const ps2_settings *s);   /* preset shown beside a Custom set */
int  ps2_settings_bind_pad(ps2_settings *s, int act, int slot, int code);  /* 0: locked */
void ps2_settings_reset_all(ps2_settings *s);      /* defaults; keeps the Custom set */
void ps2_settings_reset_pad(ps2_settings *s);      /* the shown preset's rows again */
int  ps2_settings_has_custom_pad(const ps2_settings *s);
void ps2_settings_copy_to_custom_pad(ps2_settings *s);   /* Custom = the rows shown */
int  ps2_settings_preset_matches(const ps2_settings *s);
/* The renderer says which kind of graphics chip it uses (1 integrated). With
 * graphics_auto on, this applies High on a card with its own memory and
 * Medium on integrated graphics; later defaults (Reset) follow it too. */
void ps2_settings_set_gpu(int integrated);
int  ps2_settings_auto_preset(void);   /* the preset that picks, or -1 */
void ps2_settings_load(void);
void ps2_settings_save(void);
int  ps2_settings_save_pending(void);
void ps2_settings_disable_file(void);
const char *ps2_settings_path(void);
void ps2_settings_touch(int dirty);
int  ps2_settings_take_dirty(void);

const char *ps2_action_name(int act);
const char *ps2_key_name(int scancode);
const char *ps2_padbind_name(int code);
const char *ps2_padbind_name_ex(int code, int is_gamepad);

struct ps2_ctx;
void ps2_settings_apply_game_patches(void);
/* 1 when the game itself is drawing for a 16:9 screen. */
int ps2_game_is_169(void);

const char *ps2_audio_output_status(void);   /* ps2_audio.c */

/* Stick bytes either side of 128 the game reads as centre.  The game sets 64,
 * ignoring half of each axis; this keeps only enough to hide a resting stick. */
#define PS2_PAD_GAME_CENTRE 2

float ps2_pad_axis_value(int raw, int positive);
void  ps2_pad_stick(float deadzone, float axis_scale, int diagonal, int invert, const float pad[4],
                    const float other[4], unsigned char *x, unsigned char *y);
int   ps2_pad_trigger(float button_deadzone, float value, unsigned char *pressure);
int   ps2_pad_button(float button_deadzone, float value);

#ifdef __cplusplus
}
#endif

#endif
