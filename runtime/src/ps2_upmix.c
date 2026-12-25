/* Stereo to 5.1 upmix, written for this project (Apache-2.0 like the rest).
 *
 * The game mixes in stereo.  PS2 games place sounds behind the listener by
 * sending them out of phase to the two channels, either plainly inverted or
 * through a matrix surround encoder; a surround decoder reads that back.  This
 * one works in the frequency domain:
 *
 *  - a short-time Fourier transform: 1024-point frames, half overlapping,
 *    square-root Hann windows on both sides (they sum back to exactly one);
 *  - in each frequency bin, the 2x2 covariance of left and right, averaged
 *    over about 40 ms;
 *  - its smaller eigenvalue taken as ambience (sound with no correlation
 *    between the channels: reverberation, wide noise) and the rest as one
 *    direct sound;
 *  - the direct sound's place on a circle from the channels' level difference
 *    and their correlation:  equal and in phase is the centre, one channel
 *    alone is that side, equal and out of phase is behind.  For a single
 *    sound  lr^2 + fb^2 = 1  exactly when the channels are in or out of phase;
 *  - that place mapped onto the five speakers and panned between the two
 *    nearest at constant power, the gains chosen so the speakers carry the
 *    direct sound's power;
 *  - ambience shared equally between the front and the rear pair;
 *  - the LFE channel: the sum below about 120 Hz.
 *
 * Every output is a real gain times left, right, or their sum, so nothing is
 * phase-shifted, and rear speakers take right inverted so a sound behind is in
 * phase in both.  Latency: PS2_UPMIX_LATENCY frames (21 ms). */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ps2_upmix.h"

#define N     PS2_UPMIX_LATENCY
#define LOG2N 10
#define H     (N / 2)
#define BINS  (N / 2 + 1)
#define RATE  48000.0f
#define PI_F  3.14159265358979f

/* Covariance smoothing per hop (10.7 ms): about 40 ms time constant. */
#define SMOOTH    0.77f
/* Ambience split, as amplitude: half the power front, half rear. */
#define AMB_FRONT 0.70710678f
#define AMB_REAR  0.70710678f
/* LFE level against the sum of the low band, and its band. */
#define LFE_GAIN  0.5f
#define LFE_FULL  80.0f
#define LFE_ZERO  160.0f
/* Largest gain applied to one input channel when panning. */
#define GAIN_MAX  2.0f
#define EPS       1e-10f

/* Where a rear-left sound from a common matrix encoder (left -0.87j,
 * right +0.49j) lands on the circle: atan2(-0.52, -0.853) = -148.6 degrees.
 * It is mapped to the rear speaker's 110 degrees; the side (90 degrees on the
 * circle) to the front speaker's 30. */
#define CIRCLE_SIDE  90.0f
#define CIRCLE_REAR  148.6f
#define SPK_FRONT    30.0f
#define SPK_REAR     110.0f

enum { OUT_FL, OUT_FR, OUT_C, OUT_LFE, OUT_BL, OUT_BR };

struct ps2_upmix {
    float in[2][N];                 /* input: [0,H) previous, [H,N) arriving */
    float acc[PS2_UPMIX_CHANNELS][N];   /* overlap-add of the output */
    float ready[H * PS2_UPMIX_CHANNELS];/* finished output, interleaved */
    u32   fill;                     /* frames gathered into in[][H..] so far */
    float ell[BINS], err[BINS], elr_re[BINS];
    float win[N];
    float cosv[N / 2], sinv[N / 2];
    float lfe_w[BINS];
    unsigned short rev[N];
    float zr[N], zi[N];
    float yr[3][N], yi[3][N];
};

/* In-place radix-2 FFT, forward (e^-j). */
static void fft(const ps2_upmix *u, float *re, float *im) {
    u32 i, j, len;
    for (i = 0; i < N; i++) {
        j = u->rev[i];
        if (j > i) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (len = 2; len <= N; len <<= 1) {
        u32 half = len >> 1, step = N / len, k;
        for (i = 0; i < N; i += len)
            for (k = 0; k < half; k++) {
                float wr = u->cosv[k * step], wi = -u->sinv[k * step];
                float *ar = &re[i + k], *ai = &im[i + k];
                float *br = &re[i + k + half], *bi = &im[i + k + half];
                float xr = *br * wr - *bi * wi;
                float xi = *br * wi + *bi * wr;
                *br = *ar - xr; *bi = *ai - xi;
                *ar += xr;      *ai += xi;
            }
    }
}

/* Constant-power pan of a speaker angle (degrees, positive to the right). */
static void pan(float deg, float w[PS2_UPMIX_CHANNELS]) {
    float m = fabsf(deg), t;
    int a, b;
    int front = deg >= 0.0f ? OUT_FR : OUT_FL;
    int back  = deg >= 0.0f ? OUT_BR : OUT_BL;
    int other = deg >= 0.0f ? OUT_BL : OUT_BR;
    memset(w, 0, sizeof(float) * PS2_UPMIX_CHANNELS);
    if (m <= SPK_FRONT) {
        t = m / SPK_FRONT;                         a = OUT_C;  b = front;
    } else if (m <= SPK_REAR) {
        t = (m - SPK_FRONT) / (SPK_REAR - SPK_FRONT); a = front; b = back;
    } else {
        /* 110 .. 180 is the first half of the 140 degrees to the other rear */
        t = (m - SPK_REAR) / (2.0f * (180.0f - SPK_REAR)); a = back; b = other;
    }
    if (t > 1.0f) t = 1.0f;
    w[a] = cosf(t * 0.5f * PI_F);
    w[b] = sinf(t * 0.5f * PI_F);
}

/* Circle angle (degrees) to speaker angle. */
static float circle_to_speaker(float deg) {
    float m = fabsf(deg), s;
    if (m <= CIRCLE_SIDE)
        s = m * (SPK_FRONT / CIRCLE_SIDE);
    else if (m <= CIRCLE_REAR)
        s = SPK_FRONT + (m - CIRCLE_SIDE)
                      * ((SPK_REAR - SPK_FRONT) / (CIRCLE_REAR - CIRCLE_SIDE));
    else
        s = SPK_REAR + (m - CIRCLE_REAR)
                     * ((180.0f - SPK_REAR) / (180.0f - CIRCLE_REAR));
    return deg < 0.0f ? -s : s;
}

static float gain_for(float w, float direct, float src_power) {
    float g;
    if (w <= 0.0f) return 0.0f;
    g = w * sqrtf(direct / (src_power + EPS));
    return g > GAIN_MAX ? GAIN_MAX : g;
}

static void block(ps2_upmix *u) {
    u32 n, k, c;
    float *zr = u->zr, *zi = u->zi;

    for (n = 0; n < N; n++) {
        zr[n] = u->in[0][n] * u->win[n];
        zi[n] = u->in[1][n] * u->win[n];
    }
    fft(u, zr, zi);

    for (k = 0; k < BINS; k++) {
        u32 nk = (N - k) & (N - 1);
        /* Two real transforms out of one complex one. */
        float lr_ = 0.5f * (zr[k] + zr[nk]), li = 0.5f * (zi[k] - zi[nk]);
        float rr  = 0.5f * (zi[k] + zi[nk]), ri = -0.5f * (zr[k] - zr[nk]);
        float a, b, cr, d, amb, direct, pl, pr, x, y;
        float w[PS2_UPMIX_CHANNELS] = { 0 };
        float ga_l, ga_r, g_fl, g_fr, g_c, g_bl, g_br, mr, mi, lfe;

        u->ell[k]    = SMOOTH * u->ell[k]    + (1.0f - SMOOTH) * (lr_ * lr_ + li * li);
        u->err[k]    = SMOOTH * u->err[k]    + (1.0f - SMOOTH) * (rr * rr + ri * ri);
        u->elr_re[k] = SMOOTH * u->elr_re[k] + (1.0f - SMOOTH) * (lr_ * rr + li * ri);
        a = u->ell[k];
        b = u->err[k];
        cr = u->elr_re[k];
        /* The imaginary part of the cross term only matters through |c|;
         * |c|^2 >= Re(c)^2, and using Re(c) treats quadrature sound as
         * ambience, which is what a listener hears it as. */
        d = sqrtf(0.25f * (a - b) * (a - b) + cr * cr);
        amb = 0.5f * (a + b) - d;
        if (amb < 0.0f) amb = 0.0f;
        direct = 2.0f * d;               /* a + b - 2 amb */

        if (direct > EPS) {
            pl = a - amb;
            pr = b - amb;
            x = (pr - pl) / direct;      /* -1 left .. +1 right */
            y = 2.0f * cr / direct;      /* +1 in phase .. -1 out of phase */
            pan(circle_to_speaker(atan2f(x, y) * (180.0f / PI_F)), w);
        }
        ga_l = a > EPS ? sqrtf(amb / a) : 0.0f;
        ga_r = b > EPS ? sqrtf(amb / b) : 0.0f;
        if (ga_l > 1.0f) ga_l = 1.0f;
        if (ga_r > 1.0f) ga_r = 1.0f;

        /* Direct and ambient shares scale the same input, so they add in
         * power, not amplitude. */
        g_fl = hypotf(gain_for(w[OUT_FL], direct, a), AMB_FRONT * ga_l);
        g_fr = hypotf(gain_for(w[OUT_FR], direct, b), AMB_FRONT * ga_r);
        g_bl = hypotf(gain_for(w[OUT_BL], direct, a), AMB_REAR * ga_l);
        g_br = hypotf(gain_for(w[OUT_BR], direct, b), AMB_REAR * ga_r);
        {
            float pm = 0.5f * (a + b) + cr;      /* power of (L+R)/sqrt2 */
            g_c = gain_for(w[OUT_C], direct, pm > 0.0f ? pm : 0.0f);
        }
        mr = 0.70710678f * (lr_ + rr);
        mi = 0.70710678f * (li + ri);
        lfe = u->lfe_w[k] * LFE_GAIN * 0.70710678f;   /* (L+R)/2 */

        /* pair 0: FL + j FR, pair 1: C + j LFE, pair 2: BL + j BR */
        {
            float A[3][2], B[3][2];
            A[0][0] = g_fl * lr_;   A[0][1] = g_fl * li;
            B[0][0] = g_fr * rr;    B[0][1] = g_fr * ri;
            A[1][0] = g_c * mr;     A[1][1] = g_c * mi;
            B[1][0] = lfe * mr;     B[1][1] = lfe * mi;
            A[2][0] = g_bl * lr_;   A[2][1] = g_bl * li;
            B[2][0] = -g_br * rr;   B[2][1] = -g_br * ri;
            for (c = 0; c < 3; c++) {
                u->yr[c][k] = A[c][0] - B[c][1];
                u->yi[c][k] = A[c][1] + B[c][0];
                if (k != 0 && k != N / 2) {
                    u->yr[c][N - k] = A[c][0] + B[c][1];
                    u->yi[c][N - k] = B[c][0] - A[c][1];
                }
            }
        }
    }

    for (c = 0; c < 3; c++) {
        static const int pair[3][2] = {
            { OUT_FL, OUT_FR }, { OUT_C, OUT_LFE }, { OUT_BL, OUT_BR } };
        float *yr = u->yr[c], *yi = u->yi[c];
        float *oa = u->acc[pair[c][0]], *ob = u->acc[pair[c][1]];
        for (n = 0; n < N; n++) yi[n] = -yi[n];
        fft(u, yr, yi);                  /* inverse: conj, forward, conj */
        for (n = 0; n < N; n++) {
            float s = u->win[n] * (1.0f / (float)N);
            oa[n] += yr[n] * s;
            ob[n] -= yi[n] * s;
        }
    }

    for (n = 0; n < H; n++)
        for (c = 0; c < PS2_UPMIX_CHANNELS; c++)
            u->ready[n * PS2_UPMIX_CHANNELS + c] = u->acc[c][n];
    for (c = 0; c < PS2_UPMIX_CHANNELS; c++) {
        memmove(u->acc[c], u->acc[c] + H, sizeof(float) * H);
        memset(u->acc[c] + H, 0, sizeof(float) * H);
    }
}

void ps2_upmix_reset(ps2_upmix *u) {
    memset(u->in, 0, sizeof u->in);
    memset(u->acc, 0, sizeof u->acc);
    memset(u->ready, 0, sizeof u->ready);
    memset(u->ell, 0, sizeof u->ell);
    memset(u->err, 0, sizeof u->err);
    memset(u->elr_re, 0, sizeof u->elr_re);
    u->fill = 0;
}

ps2_upmix *ps2_upmix_create(void) {
    ps2_upmix *u = (ps2_upmix *)calloc(1, sizeof *u);
    u32 i, k;
    if (!u) return NULL;
    for (i = 0; i < N; i++) {
        u32 r = 0, v = i;
        for (k = 0; k < LOG2N; k++) { r = (r << 1) | (v & 1u); v >>= 1; }
        u->rev[i] = (unsigned short)r;
        /* periodic Hann, square-rooted: sin(pi n / N) */
        u->win[i] = sinf(PI_F * (float)i / (float)N);
    }
    for (i = 0; i < N / 2; i++) {
        u->cosv[i] = cosf(2.0f * PI_F * (float)i / (float)N);
        u->sinv[i] = sinf(2.0f * PI_F * (float)i / (float)N);
    }
    for (k = 0; k < BINS; k++) {
        float f = (float)k * (RATE / (float)N);
        if (k == 0) u->lfe_w[k] = 0.0f;           /* no DC */
        else if (f <= LFE_FULL) u->lfe_w[k] = 1.0f;
        else if (f >= LFE_ZERO) u->lfe_w[k] = 0.0f;
        else u->lfe_w[k] = 0.5f + 0.5f * cosf(PI_F * (f - LFE_FULL)
                                               / (LFE_ZERO - LFE_FULL));
    }
    ps2_upmix_reset(u);
    return u;
}

void ps2_upmix_destroy(ps2_upmix *u) { free(u); }

void ps2_upmix_run(ps2_upmix *u, const s16 *in, float *out, u32 frames) {
    u32 f;
    for (f = 0; f < frames; f++) {
        u->in[0][H + u->fill] = (float)in[f * 2 + 0] * (1.0f / 32768.0f);
        u->in[1][H + u->fill] = (float)in[f * 2 + 1] * (1.0f / 32768.0f);
        memcpy(out + (size_t)f * PS2_UPMIX_CHANNELS,
               u->ready + (size_t)u->fill * PS2_UPMIX_CHANNELS,
               sizeof(float) * PS2_UPMIX_CHANNELS);
        if (++u->fill == H) {
            block(u);
            memmove(u->in[0], u->in[0] + H, sizeof(float) * H);
            memmove(u->in[1], u->in[1] + H, sizeof(float) * H);
            u->fill = 0;
        }
    }
}

/* ---- self-test ---- */

#define T_FRAMES 24000u   /* half a second; energies over the second half */

typedef struct { double e[PS2_UPMIX_CHANNELS], in, corr_rear; int bad; } t_result;

static u32 t_seed;
static float t_noise(void) {
    t_seed = t_seed * 1664525u + 1013904223u;
    return (float)(int)(t_seed >> 8 & 0xFFFFu) / 32768.0f - 1.0f;
}

/* kind: 0 silence, 1 tone, 2 two independent noises */
static void t_run(ps2_upmix *u, int kind, float hz, float gl, float gr,
                  t_result *r) {
    static s16 in[T_FRAMES * 2];
    static float out[T_FRAMES * PS2_UPMIX_CHANNELS];
    u32 f, c;
    memset(r, 0, sizeof *r);
    t_seed = 12345u;
    for (f = 0; f < T_FRAMES; f++) {
        float s = sinf(2.0f * PI_F * hz * (float)f / RATE), l, rt;
        if (kind == 0)      { l = 0.0f; rt = 0.0f; }
        else if (kind == 1) { l = gl * s; rt = gr * s; }
        else                { l = gl * t_noise(); rt = gr * t_noise(); }
        in[f * 2 + 0] = (s16)(l * 16000.0f);
        in[f * 2 + 1] = (s16)(rt * 16000.0f);
    }
    ps2_upmix_reset(u);
    ps2_upmix_run(u, in, out, T_FRAMES);
    for (f = 0; f < T_FRAMES; f++)
        for (c = 0; c < PS2_UPMIX_CHANNELS; c++) {
            float v = out[f * PS2_UPMIX_CHANNELS + c];
            if (!(v == v) || v > 8.0f || v < -8.0f) r->bad = 1;
            if (kind == 0 && v != 0.0f) r->bad = 1;
        }
    for (f = T_FRAMES / 2; f < T_FRAMES; f++) {
        const float *o = out + (size_t)f * PS2_UPMIX_CHANNELS;
        /* compare against the input that came out at this time */
        u32 src = f - PS2_UPMIX_LATENCY;
        double il = in[src * 2] / 32768.0, ir = in[src * 2 + 1] / 32768.0;
        for (c = 0; c < PS2_UPMIX_CHANNELS; c++) r->e[c] += (double)o[c] * o[c];
        r->corr_rear += (double)o[OUT_BL] * o[OUT_BR];
        r->in += il * il + ir * ir;
    }
}

static double t_mains(const t_result *r) {
    return r->e[OUT_FL] + r->e[OUT_FR] + r->e[OUT_C] + r->e[OUT_BL] + r->e[OUT_BR];
}

static int t_fail;
static void t_expect(const char *what, int ok, const t_result *r) {
    if (ok) return;
    t_fail++;
    ps2_log("  FAIL upmix: %-44s FL %.3f FR %.3f C %.3f LFE %.3f BL %.3f BR %.3f "
            "(of %.3f in)", what, r->e[OUT_FL], r->e[OUT_FR], r->e[OUT_C],
            r->e[OUT_LFE], r->e[OUT_BL], r->e[OUT_BR], r->in);
}

int ps2_upmix_selftest(void) {
    ps2_upmix *u = ps2_upmix_create();
    t_result r;
    double m;
    t_fail = 0;
    if (!u) { ps2_log("  FAIL upmix: out of memory"); return 1; }

    t_run(u, 0, 0.0f, 0.0f, 0.0f, &r);
    t_expect("silence stays exactly silent", !r.bad, &r);

    t_run(u, 1, 1000.0f, 1.0f, 1.0f, &r);
    m = t_mains(&r);
    t_expect("no NaN or wild values", !r.bad, &r);
    t_expect("equal in-phase tone goes to the centre", r.e[OUT_C] > 0.9 * m, &r);
    t_expect("centre keeps the power", m > 0.9 * r.in && m < 1.1 * r.in, &r);
    t_expect("1 kHz stays out of the LFE", r.e[OUT_LFE] < 1e-3 * m, &r);

    t_run(u, 1, 1000.0f, 1.0f, 0.0f, &r);
    m = t_mains(&r);
    t_expect("left-only tone goes front left", r.e[OUT_FL] > 0.9 * m, &r);
    t_expect("left keeps the power", m > 0.9 * r.in && m < 1.1 * r.in, &r);

    t_run(u, 1, 1000.0f, 0.0f, 1.0f, &r);
    m = t_mains(&r);
    t_expect("right-only tone goes front right", r.e[OUT_FR] > 0.9 * m, &r);

    t_run(u, 1, 1000.0f, 1.0f, -1.0f, &r);
    m = t_mains(&r);
    t_expect("out-of-phase tone goes to the rears",
             r.e[OUT_BL] + r.e[OUT_BR] > 0.9 * m, &r);
    t_expect("... evenly", fabs(r.e[OUT_BL] - r.e[OUT_BR])
                           < 0.1 * (r.e[OUT_BL] + r.e[OUT_BR]), &r);
    t_expect("... and in phase in both",
             r.corr_rear > 0.9 * sqrt(r.e[OUT_BL] * r.e[OUT_BR]), &r);
    t_expect("rear keeps the power", m > 0.9 * r.in && m < 1.1 * r.in, &r);

    t_run(u, 1, 1000.0f, 0.87f, -0.49f, &r);
    m = t_mains(&r);
    t_expect("matrix rear-left tone goes rear left",
             r.e[OUT_BL] > 0.6 * m && r.e[OUT_BL] > 2.0 * r.e[OUT_BR], &r);

    t_run(u, 1, 1000.0f, 1.0f, 0.5f, &r);
    m = t_mains(&r);
    t_expect("left-of-centre tone stays in front, left of centre",
             r.e[OUT_FL] + r.e[OUT_C] > 0.9 * m && r.e[OUT_FL] > 0.2 * m
             && r.e[OUT_C] > 0.2 * m, &r);

    t_run(u, 2, 0.0f, 1.0f, 1.0f, &r);
    m = t_mains(&r);
    t_expect("no NaN with noise", !r.bad, &r);
    t_expect("uncorrelated noise is shared front and rear",
             r.e[OUT_BL] + r.e[OUT_BR] > 0.35 * m
             && r.e[OUT_BL] + r.e[OUT_BR] < 0.65 * m, &r);
    t_expect("... with little in the centre", r.e[OUT_C] < 0.1 * m, &r);
    t_expect("noise keeps the power", m > 0.85 * r.in && m < 1.15 * r.in, &r);

    t_run(u, 1, 50.0f, 1.0f, 1.0f, &r);
    t_expect("50 Hz reaches the LFE", r.e[OUT_LFE] > 0.05 * t_mains(&r), &r);

    ps2_upmix_destroy(u);
    ps2_log("upmix selftest: %s", t_fail ? "FAILED" : "all checks passed");
    return t_fail;
}
