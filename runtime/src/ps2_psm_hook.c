/* Post-stall manoeuvres, the game side.
 *
 * Credit: the idea, the behaviour, and the parameter set are from the PC mod
 * "ACZ Enhanced Gunplay" (maneuvers.dll / maneuvers.ini) by Volcano Water,
 * Gamingroach, and SuperOstrich.  All credit to them.  This is a separate
 * implementation: it reads a few fields of the aircraft's flight block and
 * stores no game data.
 *
 * Hook: the flight update 0016D408(block).  AI aircraft use it too; only the
 * call from the player update (return address 0012437C) is touched.
 *
 * PS2_PSM_LOG=1 logs each manoeuvre; 2 also logs every player update. */
#include "ps2_psm.h"
#include "ps2_hle.h"
#include "ps2_hook.h"
#include "ps2_runtime.h"
#include "ps2_settings.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

u64 ps2_kernel_vblank_count(void);

#define FLIGHT_FN   0x0016D408u
#define PLAYER_RA   0x0012437Cu

/* fields of the flight block */
#define F_POSITION    0x180u   /* x, altitude, z */
#define F_EULER_PITCH 0x190u   /* radians, nose up positive, -90..90 degrees */
#define F_EULER_YAW   0x194u   /* gains pi when the nose is past vertical */
#define F_EULER_ROLL  0x198u   /* likewise */
#define F_SPEED       0x200u
#define F_PITCH_IN    0x20Cu   /* stick pitch, -1 forward .. +1 back */

/* The HUD shows 20.14 times the speed field; taken as knots, that is this many
 * km/h per unit. */
#define SPEED_TO_KMH  37.3f
#define PI_F          3.14159265f
#define DEG           0.0174532925f
#define MAX_BANK_RAD  0.785f   /* 45 degrees: steeper, or inverted, and it does not start */
#define LEVEL_PER_FIELD 0.8f   /* bank kept each field while active */

#define BTN_L1 (1u << 10)
#define BTN_R1 (1u << 11)

static psm_params params;
static psm_state state;
static int hooked, log_level;
static u32 block;
static float nose0, yaw0, roll_k;   /* the attitude the manoeuvre started from */
static float wrote_pitch;           /* the pitch left in the block last step */

static float rf(u32 a) { u32 w = ps2_r32(a); float f; memcpy(&f, &w, 4); return f; }
static void wf(u32 a, float f) { u32 w; memcpy(&w, &f, 4); ps2_w32(a, w); }

static float wrap(float a) { return remainderf(a, 2.0f * PI_F); }

/* Write the attitude for a nose pitch of any size in the game's Euler angles. */
static void set_attitude(u32 b, float deg) {
    float r = wrap(deg * DEG), yaw = yaw0, roll = roll_k;
    if (fabsf(r) > PI_F / 2.0f) {
        r = (r > 0.0f ? PI_F : -PI_F) - r;
        yaw = wrap(yaw + PI_F);
        roll = wrap(roll + PI_F);
    }
    wf(b + F_EULER_PITCH, r);
    wf(b + F_EULER_YAW, yaw);
    wf(b + F_EULER_ROLL, roll);
    wrote_pitch = r;
}

static void log_fields(u32 b) {
    ps2_log("psm: field %llu blk %08X pitch %.1f yaw %.1f roll %.1f speed %.3f "
            "stick %.2f/%.2f/%.2f vec %.3f %.3f %.3f pos %.1f %.1f %.1f phase %d angle %.1f",
            (unsigned long long)ps2_kernel_vblank_count(), b,
            rf(b + F_EULER_PITCH) / DEG, rf(b + F_EULER_YAW) / DEG,
            rf(b + F_EULER_ROLL) / DEG, rf(b + F_SPEED), rf(b + 0x208u),
            rf(b + F_PITCH_IN), rf(b + 0x210u), rf(b + 0x1A0u), rf(b + 0x1A4u),
            rf(b + 0x1A8u), rf(b + 0x180u), rf(b + 0x184u), rf(b + 0x188u),
            state.phase, state.angle);
}

/* Which flight this is, for things that start afresh with each mission.  A pause
 * stops the player update and resumes with the aircraft where it was; a new
 * mission or a retry puts it somewhere else. */
#define GAP_FIELDS 30u
static u64 seen_vbl;
static u32 flights, left_block;
static float left[3];
#define SAME_PLACE 300.0f   /* a few fields of flight */

static void flight_begin(u32 b) {
    u64 now = ps2_kernel_vblank_count();
    if (seen_vbl && now - seen_vbl <= GAP_FIELDS) return;
    int same = seen_vbl && b == left_block;
    for (u32 i = 0; same && i < 3; i++) same = fabsf(rf(b + F_POSITION + 4u * i) - left[i]) < SAME_PLACE;
    if (!same) __atomic_add_fetch(&flights, 1u, __ATOMIC_RELEASE);
}

static void flight_end(u32 b) {
    left_block = b;
    for (u32 i = 0; i < 3; i++) left[i] = rf(b + F_POSITION + 4u * i);
    __atomic_store_n(&seen_vbl, ps2_kernel_vblank_count(), __ATOMIC_RELEASE);
}

/* The current flight's number while the player is flying, else 0 (menus, pause,
 * loading).  Always 1 when the player update could not be hooked. */
u32 ps2_psm_flight(void) {
    if (!hooked) return 1u;
    u64 seen = __atomic_load_n(&seen_vbl, __ATOMIC_ACQUIRE);
    if (!seen || ps2_kernel_vblank_count() - seen > GAP_FIELDS) return 0u;
    return __atomic_load_n(&flights, __ATOMIC_ACQUIRE);
}

/* 1 if the manoeuvre code ran the game's step itself. */
static int post_stall_step(ps2_ctx *ctx, u32 b) {
    if (log_level > 1) log_fields(b);
    if (!ps2_cfg.post_stall) { psm_reset(&state); return 0; }

    /* another block, or a nose that is not where it was left: a new flight */
    if ((state.phase == PSM_ACTIVE || state.phase == PSM_RECOVER)
        && (b != block || fabsf(wrap(rf(b + F_EULER_PITCH) - wrote_pitch)) > 0.5f))
        psm_reset(&state);
    block = b;

    float speed = rf(b + F_SPEED);
    psm_in in = { (ps2_pad_host[0].buttons & (BTN_L1 | BTN_R1)) == (BTN_L1 | BTN_R1),
                  rf(b + F_PITCH_IN), speed * SPEED_TO_KMH,
                  1.0f / 60.0f };      /* the game steps once a call */
    /* The pitch is a clean nose-up rotation only with the wings level, so a
     * manoeuvre starts within 45 degrees of level and levels them. */
    if (state.phase == PSM_IDLE && fabsf(rf(b + F_EULER_ROLL)) > MAX_BANK_RAD)
        in.pull = 0.0f;

    psm_out out;
    int was = state.phase;
    psm_step(&params, &state, &in, &out);
    if (was == PSM_IDLE && state.phase != PSM_IDLE) {
        nose0 = rf(b + F_EULER_PITCH) / DEG;
        yaw0 = rf(b + F_EULER_YAW);
        roll_k = rf(b + F_EULER_ROLL);
        if (log_level)
            ps2_log("psm: started at %.0f km/h, pitch %.1f", in.speed_kmh, nose0);
    }
    if (!out.active) return 0;

    /* The manoeuvre owns the pitch: the game gets a centred stick, and the
     * attitude is set after its step. */
    wf(b + F_PITCH_IN, 0.0f);
    ps2_hook_call_original(FLIGHT_FN, ctx);
    roll_k *= LEVEL_PER_FIELD;
    set_attitude(b, nose0 + state.angle);
    if (out.speed_scale != 1.0f) wf(b + F_SPEED, rf(b + F_SPEED) * out.speed_scale);
    if (log_level && was != state.phase && state.phase != PSM_ACTIVE)
        ps2_log("psm: %s after %.2f s, %.0f degrees, %s",
                state.kind == PSM_KULBIT ? "kulbit" : "cobra", state.total, state.angle,
                state.phase == PSM_RECOVER ? "recovering" : "level");
    return 1;
}

static int on_flight(ps2_ctx *ctx, void *user) {
    (void)user;
    if (ctx->r[31].uw[0] != PLAYER_RA) return 0;   /* AI: touch nothing */
    u32 b = ctx->r[4].uw[0];
    flight_begin(b);
    if (!post_stall_step(ctx, b)) ps2_hook_call_original(FLIGHT_FN, ctx);
    flight_end(b);
    return 1;
}

int ps2_psm_available(void) { return hooked; }

void ps2_psm_attach(void) {
    psm_default_params(&params);
    psm_reset(&state);
    const char *lg = getenv("PS2_PSM_LOG");
    log_level = lg ? atoi(lg) : 0;
    hooked = ps2_hook_init() == 0
             && ps2_hook_replace(FLIGHT_FN, on_flight, NULL, 0, "psm") >= 0;
    if (!hooked) ps2_log("psm: not available (hooks refused; PS2_HOOK_ENTRIES=ON is needed)");
}
