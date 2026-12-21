/* Story cutscenes are 640x304 pictures that AC5's 16:9 option stretches to
 * 406 of 448 lines, at the top, leaving 42 black lines below. The picture is
 * drawn as 40 narrow strips that cannot be moved, so the game's drawing is left
 * alone: while such a cutscene is running, the final picture is enlarged to fill
 * the screen, which crops about 5% at each side. */
#include "ps2_hook.h"
#include "ps2_settings.h"

#define DMA_SEND        0x0032DA70u     /* sceDmaSend */
#define MOVIE_RETURN    0x002F1C74u     /* its call in the movie draw */
#define TOP             0x7200u         /* 2048 - 224, in 12.4 */
#define BOTTOM          (TOP + 406u * 16u)
#define SCAN_BYTES      0x4000u
#define HOLD_FIELDS     8               /* a movie frame lasts two or so */

static int active;                      /* fields left; read by the renderer */

int ps2_moviefill_active(void) {
    return ps2_cfg.movie_fill && __atomic_load_n(&active, __ATOMIC_RELAXED) > 0;
}

static int movie_hook(ps2_ctx *ctx, void *user) {
    (void)user;
    if ((u32)ctx->r[31].uw[0] != MOVIE_RETURN) return 0;
    u32 base = ctx->r[5].uw[0] & ~7u;
    for (u32 o = 0; o < SCAN_BYTES; o += 8u) {
        if (ps2_r16(base + o + 2u) != TOP || ps2_r16(base + o + 0x12u) != BOTTOM) continue;
        static int logged;
        if (!logged) { logged = 1; ps2_log("cutscene: 406-line picture, enlarging it"); }
        __atomic_store_n(&active, HOLD_FIELDS, __ATOMIC_RELAXED);
        break;
    }
    return 0;
}

void ps2_moviefill_field(void) {
    static int tried;
    int left = __atomic_load_n(&active, __ATOMIC_RELAXED);
    if (left > 0) __atomic_store_n(&active, left - 1, __ATOMIC_RELAXED);
    if (tried) return;
    tried = 1;
    if (ps2_hook_init() != 0
        || ps2_hook_before(DMA_SEND, movie_hook, NULL, 0, "cutscene fill") < 0)
        ps2_log("cutscene: fill is unavailable (no hook)");
}
