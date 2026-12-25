/* F12 screenshots.  See ps2_screenshot.h. */
#include "ps2_screenshot.h"
#include "ps2_settings.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    u8 *pixels;
    u32 w, h;
    SDL_PixelFormat format;
    char path[1100];
} shot_job;

static SDL_AtomicInt writing;

/* "screenshots" beside the settings file, or in the working folder. */
static void shot_dir(char *out, size_t n) {
    const char *cfg = ps2_settings_path();
    const char *slash = NULL;
    for (const char *p = cfg; *p; p++)
        if (*p == '/' || *p == '\\') slash = p;
    if (slash) snprintf(out, n, "%.*s/screenshots", (int)(slash - cfg), cfg);
    else snprintf(out, n, "screenshots");
}

/* Written under another name first, so a .png is never half a file. */
static int SDLCALL shot_write(void *arg) {
    shot_job *j = (shot_job *)arg;
    char part[1120];
    SDL_Surface *s = SDL_CreateSurfaceFrom((int)j->w, (int)j->h, j->format,
                                           j->pixels, (int)j->w * 4);
    snprintf(part, sizeof part, "%s.part", j->path);
    if (s && SDL_SavePNG(s, part) && SDL_RenamePath(part, j->path))
        ps2_log("screenshot: saved %s (%ux%u)", j->path, j->w, j->h);
    else
        ps2_log("screenshot: could not write %s: %s", j->path, SDL_GetError());
    SDL_DestroySurface(s);
    free(j->pixels);
    free(j);
    SDL_AddAtomicInt(&writing, -1);
    return 0;
}

void ps2_screenshot_save(const u8 *px, u32 w, u32 h, int bgra) {
    static char last[32];
    static unsigned again;
    char dir[960], stamp[32];
    time_t t = time(NULL);
    shot_job *j;
    SDL_Thread *th;
    if (!px || !w || !h) return;
    j = (shot_job *)calloc(1, sizeof *j);
    if (!j) return;
    j->pixels = (u8 *)malloc((size_t)w * h * 4u);
    if (!j->pixels) { free(j); return; }
    memcpy(j->pixels, px, (size_t)w * h * 4u);
    for (size_t i = 0, n = (size_t)w * h; i < n; i++)
        j->pixels[i * 4u + 3u] = 255;    /* the window has no transparency */
    j->w = w;
    j->h = h;
    j->format = bgra ? SDL_PIXELFORMAT_BGRA32 : SDL_PIXELFORMAT_RGBA32;
    shot_dir(dir, sizeof dir);
    SDL_CreateDirectory(dir);
    strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", localtime(&t));
    /* Several in one second get _2, _3...; never over an existing file. */
    again = strcmp(stamp, last) ? 1u : again + 1u;
    snprintf(last, sizeof last, "%s", stamp);
    for (;; again++) {
        if (again == 1u) snprintf(j->path, sizeof j->path, "%s/ac5_%s.png", dir, stamp);
        else snprintf(j->path, sizeof j->path, "%s/ac5_%s_%u.png", dir, stamp, again);
        if (!SDL_GetPathInfo(j->path, NULL)) break;
    }
    SDL_AddAtomicInt(&writing, 1);
    th = SDL_CreateThread(shot_write, "screenshot", j);
    if (th) SDL_DetachThread(th);
    else shot_write(j);
}

void ps2_screenshot_finish(void) {
    for (int i = 0; i < 500 && SDL_GetAtomicInt(&writing); i++) SDL_Delay(10);
}
