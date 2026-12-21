/* Jets snapping to wrong headings in replays.
 *
 * The rotation blends 0032A6B0 and 003102B0, both (out, a, b, f12 = fraction)
 * on Euler angle vectors, take sqrt(1 - dot*dot) from an unclamped dot.  The
 * PS2 rounds toward zero, so dot never exceeds 1 there.  With the host's
 * round-to-nearest it can, for nearly identical inputs, and the result is a
 * wrong rotation.  These two functions, and what they call, run rounding
 * toward zero (IEEE chop, close to but not bit-exact PS2 arithmetic).
 *
 * The rounding mode belongs to the host thread.  A guest function can be
 * preempted, which runs interrupt handlers on the same thread, so
 * ps2_preempt() calls ps2_jetfix_pause/resume around all it does.
 *
 * PS2_JET_FIX=0 turns the fix off.  PS2_TRACE_SLERP=1 counts bad results:
 * the inputs nearly equal and the output far from them. */
#include "ps2_jetfix.h"
#include "ps2_hook.h"
#include "ps2_runtime.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__x86_64__)
#include <xmmintrin.h>
#define JF_CHOP 0x6000u
static unsigned jf_get_rc(void) { return _mm_getcsr() & JF_CHOP; }
static void jf_set_rc(unsigned rc) { _mm_setcsr((_mm_getcsr() & ~JF_CHOP) | rc); }
#else
#define JF_CHOP 0u
static unsigned jf_get_rc(void) { return 0; }
static void jf_set_rc(unsigned rc) { (void)rc; }
#endif

u64 ps2_kernel_vblank_count(void);

static const u32 jf_addr[2] = { 0x0032A6B0u, 0x003102B0u };
static int jf_fix = 1, jf_trace;
static __thread int jf_active;        /* this thread is rounding toward zero */
static __thread unsigned jf_outer;    /* and had this mode before */
static unsigned long long jf_calls[2], jf_near[2], jf_bad[2];

int ps2_jetfix_pause(void) {
    if (!jf_active) return 0;
    jf_active = 0;
    jf_set_rc(jf_outer);
    return 1;
}

void ps2_jetfix_resume(int paused) {
    if (!paused) return;
    jf_outer = jf_get_rc();
    jf_set_rc(JF_CHOP);
    jf_active = 1;
}

static void jf_call(u32 fn, ps2_ctx *ctx) {
    if (!jf_fix) {
        ps2_hook_call_original(fn, ctx);
        return;
    }
    int was_active = jf_active;
    unsigned was_outer = jf_outer, mode = jf_get_rc();
    jf_outer = mode;
    jf_active = 1;
    jf_set_rc(JF_CHOP);
    ps2_hook_call_original(fn, ctx);
    jf_set_rc(mode);
    jf_active = was_active;
    jf_outer = was_outer;
}

static void jf_vec(u32 at, float v[3]) {
    for (int i = 0; i < 3; i++) {
        u32 w = ps2_r32(at + 4u * (u32)i);
        memcpy(&v[i], &w, 4);
    }
}

static float jf_apart(float x, float y) {
    return fabsf(remainderf(x - y, 6.2831853f));
}

/* Two Euler vectors far apart, allowing for the second way of writing the same
 * rotation (middle angle mirrored, the other two turned by half a circle). */
static int jf_differs(const float a[3], const float o[3]) {
    for (int m = -1; m < 3; m++) {
        int same = 1;
        for (int i = 0; i < 3; i++) {
            float want = m < 0 ? a[i] : i == m ? 3.14159265f - a[i] : a[i] + 3.14159265f;
            if (!(jf_apart(o[i], want) <= 0.05f)) same = 0;
        }
        if (same) return 0;
    }
    return 1;
}

static int jf_replace(ps2_ctx *ctx, void *user) {
    int n = (int)(uintptr_t)user;
    if (!jf_trace) {
        jf_call(jf_addr[n], ctx);
        return 1;
    }
    u32 out = ctx->r[4].uw[0], ra = ctx->r[31].uw[0];
    float a[3], b[3], o[3], k = ctx->f[12].f;
    jf_vec(ctx->r[5].uw[0], a);       /* before the call: out may be a */
    jf_vec(ctx->r[6].uw[0], b);
    jf_call(jf_addr[n], ctx);
    jf_vec(out, o);
    int nearby = 1, turned = 0;
    for (int i = 0; i < 3; i++) {
        if (!(jf_apart(a[i], b[i]) <= 0.01f)) nearby = 0;
        if (fabsf(a[i]) > 0.1f) turned = 1;
    }
    jf_calls[n]++;
    if (nearby && turned) {
        jf_near[n]++;
        if (jf_differs(a, o) && ++jf_bad[n] <= 20u)
            ps2_log("slerp: bad result at field %llu, %08X from %08X, t %.3f: "
                    "in %.4f %.4f %.4f out %.4f %.4f %.4f",
                    (unsigned long long)ps2_kernel_vblank_count(), jf_addr[n], ra,
                    k, a[0], a[1], a[2], o[0], o[1], o[2]);
    }
    return 1;
}

void ps2_jetfix_report(void) {
    if (!jf_trace) return;
    for (int i = 0; i < 2; i++)
        ps2_log("slerp: %08X: %llu calls, %llu with nearly equal inputs, %llu bad "
                "(fix %s)", jf_addr[i], jf_calls[i], jf_near[i], jf_bad[i],
                jf_fix ? "on" : "off");
}

void ps2_jetfix_attach(void) {
    const char *e = getenv("PS2_JET_FIX");
    jf_fix = !(e && *e == '0');
    e = getenv("PS2_TRACE_SLERP");
    jf_trace = e && *e && *e != '0';
    if (!jf_fix && !jf_trace) return;
    if (ps2_hook_init() != 0
        || ps2_hook_replace(jf_addr[0], jf_replace, (void *)0, 0, "jet-fix") < 0
        || ps2_hook_replace(jf_addr[1], jf_replace, (void *)1, 0, "jet-fix") < 0)
        ps2_log("jetfix: not available (hooks refused; PS2_HOOK_ENTRIES=ON is needed)");
}
