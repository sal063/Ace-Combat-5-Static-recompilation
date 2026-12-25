#version 450
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(set = 0, binding = 0) uniform sampler2D src;
layout(push_constant) uniform PC {
    vec4 map;
    vec4 bound;
    vec4 opts;
    vec4 grade;
    vec4 deband;    /* x threshold (colour units, 0 off), y radius as a
                     * fraction of the picture height, z 1 difference view */
} pc;

vec2 texel;
vec2 lo, hi;

vec3 tap(vec2 uv) { return texture(src, clamp(uv, lo, hi)).rgb; }

vec3 filtered(vec2 uv, vec2 dtex) {
    vec2 size = vec2(textureSize(src, 0));
    if (pc.opts.x < 0.5) {
        ivec2 p = ivec2(floor(clamp(uv, lo, hi) * size));
        return texelFetch(src, p, 0).rgb;
    }
    if (pc.opts.x > 1.5) {
        vec2 t = uv * size - 0.5;
        vec2 scale = max(1.0 / max(dtex, vec2(1e-6)), vec2(1.0));
        vec2 f = fract(t);
        vec2 region = 0.5 - 0.5 / scale;
        vec2 d = f - 0.5;
        f = (d - clamp(d, -region, region)) * scale + 0.5;
        return tap((floor(t) + f + 0.5) / size);
    }
    return tap(uv);
}

vec3 downsample(vec2 uv, vec2 dtex, vec2 one) {
    /* Hardware linear sampling already covers 2x2 source texels per tap. */
    ivec2 n = ivec2(clamp(ceil(dtex * 0.5 - 0.01), vec2(1.0), vec2(4.0)));
    if (n.x == 1 && n.y == 1) return tap(uv);
    vec2 step = dtex / vec2(n) * one;
    vec2 first = uv - 0.5 * dtex * one + 0.5 * step;
    vec3 sum = vec3(0.0);
    for (int y = 0; y < n.y; y++)
        for (int x = 0; x < n.x; x++)
            sum += tap(first + vec2(float(x), float(y)) * step);
    return sum / float(n.x * n.y);
}

vec3 fxaa(vec2 uv, vec3 rgbM) {
    const vec3 L = vec3(0.299, 0.587, 0.114);
    vec3 rgbNW = tap(uv + vec2(-1.0, -1.0) * texel);
    vec3 rgbNE = tap(uv + vec2( 1.0, -1.0) * texel);
    vec3 rgbSW = tap(uv + vec2(-1.0,  1.0) * texel);
    vec3 rgbSE = tap(uv + vec2( 1.0,  1.0) * texel);
    float lNW = dot(rgbNW, L), lNE = dot(rgbNE, L);
    float lSW = dot(rgbSW, L), lSE = dot(rgbSE, L), lM = dot(rgbM, L);
    float lMin = min(lM, min(min(lNW, lNE), min(lSW, lSE)));
    float lMax = max(lM, max(max(lNW, lNE), max(lSW, lSE)));
    vec2 dir = vec2(-((lNW + lNE) - (lSW + lSE)), (lNW + lSW) - (lNE + lSE));
    float reduce = max((lNW + lNE + lSW + lSE) * 0.03125, 1.0 / 128.0);
    float rcp = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
    dir = clamp(dir * rcp, vec2(-8.0), vec2(8.0)) * texel;
    vec3 a = 0.5 * (tap(uv + dir * (1.0 / 3.0 - 0.5)) + tap(uv + dir * (2.0 / 3.0 - 0.5)));
    vec3 b = a * 0.5 + 0.25 * (tap(uv - dir * 0.5) + tap(uv + dir * 0.5));
    float lB = dot(b, L);
    return (lB < lMin || lB > lMax) ? a : b;
}

vec3 sharpen(vec2 uv, vec3 c, float amount) {
    vec3 n = tap(uv + vec2(0.0, -texel.y));
    vec3 s = tap(uv + vec2(0.0,  texel.y));
    vec3 e = tap(uv + vec2( texel.x, 0.0));
    vec3 w = tap(uv + vec2(-texel.x, 0.0));
    vec3 mn = min(c, min(min(n, s), min(e, w)));
    vec3 mx = max(c, max(max(n, s), max(e, w)));
    vec3 blur = (n + s + e + w) * 0.25;
    return clamp(c + (c - blur) * (amount * 2.0), mn, mx);
}

/* Screen-fixed noise (interleaved gradient noise), so nothing crawls on a
 * still picture. */
float ign(vec2 p) {
    return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

/* Debanding.  The picture is 8 bits a channel, so a slow gradient is drawn as
 * flat steps one level apart, each channel stepping at its own place.  Three
 * rings of four source taps look around the pixel; a ring counts only if each
 * of its taps is within the threshold of the pixel in every channel, so the
 * result can never move further than the threshold: edges, HUD, and texture
 * with more contrast than that stay as they were.  `weight` comes back 0 where
 * nothing is to be done, which includes areas of one solid colour. */
vec3 deband(vec2 uv, vec3 c, float radius, vec2 one, out float weight) {
    float th = pc.deband.x;
    float turn = 6.2831853 * ign(gl_FragCoord.xy + vec2(47.0, 17.0));
    float reach = 0.75 + 0.5 * ign(gl_FragCoord.yx + vec2(113.0, 71.0));
    vec3 sum = vec3(0.0);
    float total = 0.0, spread = 0.0;
    weight = 0.0;
    for (int i = 0; i < 3; i++) {
        float a = turn + float(i) * 0.5235988;      /* 30 degrees apart */
        vec2 d = vec2(cos(a), sin(a)) * (radius * reach * float(i + 1) / 3.0);
        vec2 e = vec2(-d.y, d.x);
        vec3 p = tap(uv + d * one), q = tap(uv - d * one);
        vec3 r = tap(uv + e * one), s = tap(uv - e * one);
        vec3 far = max(max(abs(p - c), abs(q - c)), max(abs(r - c), abs(s - c)));
        float m = max(far.r, max(far.g, far.b));
        float w = 1.0 - smoothstep(0.75 * th, th, m);
        sum += w * 0.25 * (p + q + r + s);
        total += w;
        weight = max(weight, w);
        if (w > 0.0) spread = max(spread, m);
    }
    if (total <= 0.0 || spread < 0.25 / 255.0) { weight = 0.0; return c; }
    return mix(c, sum / total, weight);
}

vec3 graded(vec3 c) {
    c += pc.grade.x;
    c = (c - 0.5) * pc.grade.y + 0.5;
    if (abs(pc.grade.z - 1.0) > 0.001) c = pow(max(c, vec3(0.0)), vec3(1.0 / pc.grade.z));
    if (abs(pc.opts.w - 1.0) > 0.001) c = mix(vec3(dot(c, vec3(0.299, 0.587, 0.114))), c, pc.opts.w);
    return clamp(c, 0.0, 1.0);
}

void main() {
    vec2 uv = v_uv * pc.map.xy + pc.map.zw;
    vec2 size = vec2(textureSize(src, 0));
    vec2 dtex = fwidth(uv * size);
    bool shrink = max(dtex.x, dtex.y) > 1.01;
    if (any(lessThan(v_uv, pc.bound.xy)) || any(greaterThan(v_uv, pc.bound.zw))) {
        out_color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    if (pc.grade.w < 0.5 && pc.opts.x > 0.5 && pc.opts.x < 1.5 && !shrink) {
        out_color = vec4(texture(src, uv).rgb, 1.0);
        return;
    }
    if (pc.grade.w > 1.5) {
        /* Depth view: src is a depth image.  0 = nothing drawn (cleared),
         * larger = nearer.  The scale is logarithmic because PS2 depth values
         * crowd near zero once normalised. */
        ivec2 p = ivec2(clamp(uv, vec2(0.0), vec2(1.0)) * (size - 1.0));
        float d = texelFetch(src, p, 0).r;
        if (d <= 0.0) {
            out_color = vec4(0.05, 0.05, 0.25, 1.0);
            return;
        }
        float l = log2(d);                      /* about -32 .. 0 */
        if (pc.grade.w < 2.5)
            /* AC Zero's scene lies around 2^-16 .. 2^-11. */
            out_color = vec4(vec3(clamp((l + 20.0) / 11.0, 0.03, 1.0)), 1.0);
        else
            out_color = vec4(fract(l), fract(l * 4.0), fract(l * 16.0), 1.0);
        return;
    }
    texel = 1.0 / size;
    lo = (pc.bound.xy * pc.map.xy + pc.map.zw) + 0.5 * texel;
    hi = (pc.bound.zw * pc.map.xy + pc.map.zw) - 0.5 * texel;
    vec2 one = texel;               /* one source texel */
    vec3 c = shrink && pc.opts.x > 0.5 ? downsample(uv, dtex, texel)
                                       : filtered(uv, dtex);
    if (shrink) texel *= max(dtex, vec2(1.0));
    if (pc.opts.y > 0.5) c = fxaa(uv, c);
    if (pc.opts.z > 0.001) c = sharpen(uv, c, pc.opts.z);
    /* Deband after FXAA (which rebuilds the pixel from single taps) and after
     * sharpening (which would otherwise enlarge the steps), and before the
     * colour controls (which can stretch them).  The dither goes last, on the
     * value about to be rounded to 8 bits.  It is under half a level either
     * way, so it cannot disturb a value that is already a whole level. */
    float weight = 0.0;
    vec3 smoothed = c;
    if (pc.deband.x > 0.0)
        smoothed = deband(uv, c, pc.deband.y * (hi.y - lo.y + one.y) / one.y,
                          one, weight);
    vec3 result = graded(smoothed);
    if (weight > 0.0)
        result = clamp(result + (ign(gl_FragCoord.xy) - 0.5) * (0.98 / 255.0),
                       0.0, 1.0);
    if (pc.deband.z > 0.5) {
        /* Test aid: what debanding changed in the 8-bit output, 32 levels of
         * grey per level of change. */
        vec3 was = floor(graded(c) * 255.0 + 0.5);
        result = abs(floor(result * 255.0 + 0.5) - was) * (32.0 / 255.0);
    }
    out_color = vec4(result, 1.0);
}
