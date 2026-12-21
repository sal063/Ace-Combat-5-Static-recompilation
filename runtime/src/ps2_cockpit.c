/* Cockpit side pieces with a widened view.
 *
 * 001E6E38 splits the cockpit model into five groups of parts, one front and
 * two a side, and shows (001EB060) or hides (001EB0D8) each according to how
 * far the camera has turned.  Looking ahead, only the front group is shown,
 * which is enough for the game's own view but not for a wider one.  While the
 * view is widened, its hide calls show the group instead. */
#include "ps2_cockpit.h"
#include "ps2_hook.h"
#include "ps2_runtime.h"
#include "ps2_settings.h"

#define HIDE_FN  0x001EB0D8u
#define SHOW_FN  0x001EB060u
#define VIS_LO   0x001E6E38u   /* the cockpit visibility routine */
#define VIS_HI   0x001E7010u   /* just past its last hide call */

static int on_hide(ps2_ctx *ctx, void *user) {
    (void)user;
    u32 ra = ctx->r[31].uw[0];
    if (ra <= VIS_LO || ra > VIS_HI) return 0;
    if (ps2_cfg.fov_extra <= 0.0f && !ps2_cfg.widescreen) return 0;
    ps2_hook_call_original(SHOW_FN, ctx);
    return 1;
}

void ps2_cockpit_attach(void) {
    if (ps2_hook_init() != 0 || ps2_hook_replace(HIDE_FN, on_hide, NULL, 0, "cockpit") < 0)
        ps2_log("cockpit: cannot hook %08X; side pieces stay as the game draws them",
                HIDE_FN);
}
