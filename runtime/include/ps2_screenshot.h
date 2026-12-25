#ifndef PS2_SCREENSHOT_H
#define PS2_SCREENSHOT_H
/* F12 screenshots: the window as shown (game picture, post-processing, and any
 * open menu), saved as PNG in a "screenshots" folder beside the settings file.
 * The file holds the game's artwork: for the player's own use. */
#include "ps2_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Copies the pixels (4 bytes each, w * 4 per row; bgra: blue first) and writes
 * them on a background thread, so the caller does not wait for the file.
 * Logs where the file went.  Any thread. */
void ps2_screenshot_save(const u8 *px, u32 w, u32 h, int bgra);
/* Waits for files still being written; call before the program ends. */
void ps2_screenshot_finish(void);

#ifdef __cplusplus
}
#endif

#endif
