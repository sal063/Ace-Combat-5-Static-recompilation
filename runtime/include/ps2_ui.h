#ifndef PS2_UI_H
#define PS2_UI_H

#include <SDL3/SDL.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    SDL_Window      *window;
    VkInstance       instance;
    VkPhysicalDevice phys;
    VkDevice         device;
    uint32_t         queue_family;
    VkQueue          queue;
    VkFormat         color_format;
    uint32_t         image_count;
    float            max_anisotropy;
    uint32_t         api_version;
} ps2_ui_init_info;

int  ps2_ui_init(const ps2_ui_init_info *info);
void ps2_ui_shutdown(void);
int  ps2_ui_event(const SDL_Event *e);
/* Once per presented frame: hides an idle mouse pointer. */
void ps2_ui_cursor_idle(void);
int  ps2_ui_visible(void);
void ps2_ui_set_visible(int on);
int  ps2_ui_blocks_game_input(void);
void ps2_ui_draw(VkCommandBuffer cmd);
void ps2_ui_swapchain_changed(uint32_t image_count);

typedef struct {
    uint32_t scale;
    uint32_t guest_w, guest_h;
    uint32_t targets;
    uint64_t bytes_at_1x;
    uint32_t max_scale;
    uint32_t auto_scale;
    uint32_t failed_scale;
    float    max_line_width;
} ps2_render_info;

SDL_Gamepad *ps2_video_gamepad(void);
SDL_Joystick *ps2_video_joystick(void);
SDL_JoystickID ps2_video_controller_id(void);
const char *ps2_video_controller_name(void);
int ps2_video_controller_is_gamepad(void);
float ps2_video_pad_action(int act);
void ps2_video_select_gamepad(SDL_JoystickID id);
void ps2_video_render_info(ps2_render_info *out);

#ifdef __cplusplus
}
#endif

#endif
