/* Post-stall manoeuvre state machine (pure logic, no game access, so it is
 * unit tested: tools/psm_test.c).
 *
 * Credit: behaviour and parameter set follow the PC mod "ACZ Enhanced Gunplay"
 * (maneuvers.dll / maneuvers.ini) by Volcano Water, Gamingroach, and
 * SuperOstrich.  All credit to them. */
#include "ps2_psm.h"

#include <string.h>

void psm_default_params(psm_params *p) {
    /* the PC mod's published defaults */
    p->max_speed_kmh = 550.0f;
    p->pitch_boost = 3.6f;
    p->base_pitch_deg_s = 54.0f;
    p->speed_drain = 0.18f;
    p->speed_floor = 0.55f;
    p->cobra_angle_deg = 120.0f;
    p->kulbit_angle_deg = 360.0f;
    p->max_time_s = 6.0f;
    p->cooldown_s = 1.0f;
    p->pitch_threshold = 0.5f;
}

void psm_reset(psm_state *s) { memset(s, 0, sizeof *s); }

void psm_step(const psm_params *p, psm_state *s, const psm_in *in, psm_out *o) {
    o->active = 0;
    o->speed_scale = 1.0f;
    float dt = in->dt > 0.0f ? in->dt : 0.0f;
    float rate = p->base_pitch_deg_s * p->pitch_boost;
    s->t += dt;
    if (!in->combo) s->latch = 0;          /* one manoeuvre per press */
    switch (s->phase) {
    case PSM_IDLE:
        if (!in->combo || s->latch || in->pull < p->pitch_threshold
            || in->speed_kmh > p->max_speed_kmh)
            break;
        s->phase = PSM_ACTIVE;
        s->kind = PSM_COBRA;
        s->t = s->total = s->angle = 0.0f;
        s->released = 0;
        s->entry_speed = in->speed_kmh;
        __attribute__((fallthrough));
        /* the first step already acts */
    case PSM_ACTIVE: {
        if (!in->combo) s->released = 1;
        s->total += dt;
        s->angle += rate * dt;
        /* still held at the top of the cobra: carry on round into a kulbit */
        if (s->kind == PSM_COBRA && s->angle >= p->cobra_angle_deg && !s->released)
            s->kind = PSM_KULBIT;
        float target = s->kind == PSM_KULBIT ? p->kulbit_angle_deg : p->cobra_angle_deg;
        int done = s->angle >= target;
        if (done) s->angle = target;
        o->active = 1;
        float scale = 1.0f - p->speed_drain * dt;
        float floor_speed = p->speed_floor * s->entry_speed;
        if (in->speed_kmh * scale < floor_speed)
            scale = in->speed_kmh > 0.0f ? floor_speed / in->speed_kmh : 1.0f;
        if (scale < 1.0f) o->speed_scale = scale;
        if (done || s->total >= p->max_time_s) {
            /* a cobra comes back down; a whole kulbit is already level */
            s->phase = s->kind == PSM_KULBIT && done ? PSM_COOLDOWN : PSM_RECOVER;
            s->t = 0.0f;
            s->latch = 1;
        }
        break;
    }
    case PSM_RECOVER:
        /* push the nose down at the manoeuvre's own rate, never past level */
        s->angle -= rate * dt;
        o->active = 1;
        if (s->angle <= 0.0f) {
            s->angle = 0.0f;
            s->phase = PSM_COOLDOWN;
            s->t = 0.0f;
        }
        break;
    case PSM_COOLDOWN:
        if (s->t >= p->cooldown_s) { s->phase = PSM_IDLE; s->t = 0.0f; }
        break;
    }
}
