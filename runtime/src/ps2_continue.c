/* Continue at start-up.
 *
 * The game reads the whole save at start-up but picks none of its three files,
 * so Campaign has no Continue until one is loaded by hand.  Once that read has
 * succeeded, this runs the Load screen's own routine (0027DA20) for the file
 * last saved or loaded (with no record yet, the file with the most flight
 * time) and marks a campaign as in progress, which is what puts Continue on
 * the menu.  The start-up screen clears that mark when its read succeeds, so
 * both happen after it has finished. */
#include "ps2_continue.h"
#include "ps2_hook.h"
#include "ps2_runtime.h"
#include "ps2_settings.h"

#define READ_POLL_FN   0x0027E628u   /* 1 once the card read has succeeded */
#define BOOT_POLL_RA   0x0028BC5Cu   /* its call from the start-up screen */
#define BOOT_SCREEN_FN 0x0028BC40u   /* the start-up screen's step */
#define LOAD_FILE_FN   0x0027DA20u   /* the chosen file into the campaign */

#define OPTIONS_PTR    0x004432ACu
#define GAME_OFF       0x4C60u       /* +0x6A: the chosen file, 0..2 */
#define CARD_OFF       0x4C7Cu       /* +0x99C: the save data read from the card */
#define FILES_OFF      0xA0B0u
#define FILE_SIZE      0x3580u
#define FILE_TIME_OFF  0x1EB8u       /* flight seconds; 0 in an unused file */
#define NFILES         3
#define FLAGS_OFF      0x6Cu         /* in the game object */
#define IN_CAMPAIGN    0x0200u       /* Continue is offered */

static int ready;                    /* the start-up read is done */
static int pending;                  /* ...and its file still to load */
static u64 seen[NFILES];

static int ram_ok(u32 a, u32 n) { return a >= 0x00100000u && a < 0x02000000u - n; }

static u32 object_at(u32 off) {
    u32 o = ps2_r32(OPTIONS_PTR);
    if (!ram_ok(o, off + 4u)) return 0;
    u32 p = ps2_r32(o + off);
    return ram_ok(p, 0x1000u) ? p : 0;
}

static u32 files_base(void) {
    u32 card = object_at(CARD_OFF);
    if (!card) return 0;
    u32 store = ps2_r32(card + 0x99Cu);
    return ram_ok(store, FILES_OFF + NFILES * FILE_SIZE) ? store + FILES_OFF : 0;
}

static u64 file_hash(u32 base, int n) {
    const u8 *p = ps2_ram + base + (u32)n * FILE_SIZE;
    u64 h = 1469598103934665603ull;
    for (u32 i = 0; i < FILE_SIZE; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static u32 file_time(u32 base, int n) {
    return ps2_r32(base + (u32)n * FILE_SIZE + FILE_TIME_OFF);
}

static void remember(int n) {
    if (n < 0 || n >= NFILES || ps2_cfg.last_save_file == n) return;
    ps2_cfg.last_save_file = n;
    ps2_settings_save();
}

static int choose(u32 base) {
    int n = ps2_cfg.last_save_file;
    if (n >= 0 && n < NFILES && file_time(base, n)) return n;
    int best = -1;
    u32 most = 0;
    for (int i = 0; i < NFILES; i++)
        if (file_time(base, i) > most) { most = file_time(base, i); best = i; }
    return best;
}

static int on_read_poll(ps2_ctx *ctx, void *user) {
    (void)user;
    const int boot = ctx->r[31].uw[0] == BOOT_POLL_RA;
    ps2_hook_call_original(READ_POLL_FN, ctx);
    if (boot && !ready && ctx->r[2].uw[0] == 1u) pending = 1;
    return 1;
}

static int after_boot_screen(ps2_ctx *ctx, void *user) {
    (void)user;
    if (!pending) return 0;
    pending = 0;
    u32 base = files_base(), game = object_at(GAME_OFF);
    if (!base || !game) return 0;
    ready = 1;
    for (int i = 0; i < NFILES; i++) seen[i] = file_hash(base, i);
    int n = ps2_cfg.auto_continue ? choose(base) : -1;
    if (n < 0) return 0;
    ps2_ctx saved = *ctx;
    ps2_w8(game + 0x6Au, (u8)n);
    ps2_dispatch(ctx, LOAD_FILE_FN);
    *ctx = saved;
    ps2_w16(game + FLAGS_OFF, (u16)(ps2_r16(game + FLAGS_OFF) | IN_CAMPAIGN));
    ps2_log("continue: File %02d loaded at start-up (%u s of flight)", n + 1,
            file_time(base, n));
    return 0;
}

/* A load by hand. */
static int after_load(ps2_ctx *ctx, void *user) {
    (void)ctx; (void)user;
    u32 game = object_at(GAME_OFF);
    if (game) remember(ps2_r8(game + 0x6Au));
    return 0;
}

void ps2_continue_field(void) {
    static unsigned tick;
    if (!ready || ++tick % 30u) return;
    u32 base = files_base();
    if (!base) return;
    int changed = -1, count = 0;
    for (int i = 0; i < NFILES; i++) {
        u64 h = file_hash(base, i);
        if (h != seen[i]) { seen[i] = h; changed = i; count++; }
    }
    /* A save rewrites one file; all of them changing is another card. */
    if (count == 1) remember(changed);
}

void ps2_continue_attach(void) {
    if (ps2_hook_init() != 0
        || ps2_hook_replace(READ_POLL_FN, on_read_poll, NULL, 0, "continue") < 0
        || ps2_hook_after(BOOT_SCREEN_FN, after_boot_screen, NULL, 0, "continue") < 0
        || ps2_hook_after(LOAD_FILE_FN, after_load, NULL, 0, "continue") < 0)
        ps2_log("continue: cannot hook the save routines; load a file by hand");
}
