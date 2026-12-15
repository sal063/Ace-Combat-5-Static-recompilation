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

#define PS2_KEY_MOUSE 512
enum { PS2_MOUSE_WHEEL_UP = 6, PS2_MOUSE_WHEEL_DOWN, PS2_MOUSE_CODES };
#define PS2_KEY_CODES (PS2_KEY_MOUSE + PS2_MOUSE_CODES)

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
#define PS2_INTERNAL_RES_MAX 8

typedef struct ps2_settings {
    int   preset;
    int   internal_res;
    int   tex_filter;
    int   anisotropy;
    int   deinterlace;
    int   fxaa;
    float sharpen;
    int   scale_filter;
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
    int   present_mode;
    int   fps_limit;
    int   interp_fps;
    int   show_fps;
    float ui_scale;
    int   block_input_in_menu;
    int   square_latch;
    int   key[PS2_ACT_COUNT][PS2_BIND_SLOTS];
    int   pad[PS2_ACT_COUNT][PS2_BIND_SLOTS];
    float deadzone;
    float axis_scale;
    float button_deadzone;
    int   diagonal;
    int   invert[2];
    int   mouse_enabled, mouse_roll, mouse_invert_y;
    float mouse_sens, mouse_look_sens;
    int   mouse_look[PS2_BIND_SLOTS];
} ps2_settings;

extern ps2_settings ps2_cfg;

enum { PS2_CFG_SWAPCHAIN = 1, PS2_CFG_WINDOW = 2, PS2_CFG_SAMPLER = 4,
       PS2_CFG_FPS = 8, PS2_CFG_SAVE = 16 };

void ps2_settings_defaults(ps2_settings *s);
void ps2_settings_default_bindings(ps2_settings *s, int keyboard, int pad);
void ps2_settings_apply_preset(ps2_settings *s, int preset);
int  ps2_settings_preset_matches(const ps2_settings *s);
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
int  ps2_ws_cam_hook(struct ps2_ctx *ctx, void *user);   /* hook for the camera builder */
int  ps2_ws_world(void);   /* 1 while the 3D picture uses the widescreen projection */
extern float ps2_ws_ky;   /* vertical restore for the widescreen 3D layer, 1 when off */

#define PS2_PAD_GAME_DEADZONE 0.5f

float ps2_pad_axis_value(int raw, int positive);
float ps2_pad_past_deadzone(float f);
void  ps2_pad_stick(float deadzone, float axis_scale, int diagonal, int invert, const float pad[4],
                    const float other[4], unsigned char *x, unsigned char *y);
int   ps2_pad_trigger(float button_deadzone, float value, unsigned char *pressure);
int   ps2_pad_button(float button_deadzone, float value);

#ifdef __cplusplus
}
#endif

#endif
