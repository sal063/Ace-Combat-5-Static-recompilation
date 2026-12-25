/* Unit test of the post-stall manoeuvre state machine.
 * Credit: behaviour follows the PC mod ACZ Enhanced Gunplay (Volcano Water,
 * Gamingroach, SuperOstrich). */
#include "ps2_psm.h"
#include <math.h>
#include <stdio.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

/* hold L1+R1 for `hold` fields, then 10 seconds in all */
static void run(float speed, int hold, float pull, float *peak, float *end, float *speed_out) {
    psm_params p; psm_default_params(&p);
    psm_state s; psm_reset(&s);
    float v = speed;
    *peak = 0;
    for (int i = 0; i < 600; i++) {
        psm_in in = { i < hold, pull, v, 1.0f / 60.0f };
        psm_out o;
        psm_step(&p, &s, &in, &o);
        v *= o.speed_scale;
        if (s.angle > *peak) *peak = s.angle;
        CHECK(s.angle >= 0.0f, "nose taken below the entry pitch: %f", s.angle);
    }
    *end = s.angle; *speed_out = v;
    CHECK(s.phase == PSM_IDLE, "not finished (phase %d)", s.phase);
}

int main(void) {
    float peak, end, v;
    run(400, 10, 1, &peak, &end, &v);
    CHECK(fabsf(peak - 120) < 0.5f && end == 0, "released: cobra and back, %f %f", peak, end);
    CHECK(v < 400 && v >= 400 * 0.55f - 0.1f, "speed drained within the floor: %f", v);
    run(400, 600, 1, &peak, &end, &v);
    CHECK(fabsf(peak - 360) < 0.5f && fabsf(end - 360) < 0.5f, "held: kulbit, %f %f", peak, end);
    run(400, 50, 1, &peak, &end, &v);
    CHECK(fabsf(peak - 360) < 0.5f, "a kulbit finishes after the buttons are let go: %f", peak);
    run(700, 600, 1, &peak, &end, &v);
    CHECK(peak == 0 && v == 700, "no start above the speed limit");
    run(400, 0, 1, &peak, &end, &v);
    CHECK(peak == 0, "no start without L1+R1");
    run(400, 600, 0.2f, &peak, &end, &v);
    CHECK(peak == 0, "no start without pulling back");
    printf(fails ? "psm_test: %d failure(s)\n" : "psm_test: ok\n", fails);
    return fails != 0;
}
