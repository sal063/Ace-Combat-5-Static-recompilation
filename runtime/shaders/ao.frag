#version 450
// Experimental crease darkening from the PS2 depth buffer.
//
// Assumes stored depth is linear in 1/w (the usual PS2 perspective mapping;
// not derived for this game).  Then a flat surface is a linear ramp in screen
// space, so the average of two samples mirrored about a pixel equals the
// pixel's own depth.  If the average is nearer (larger), the pixel sits in a
// crease.  This needs no camera parameters.  It is not XeGTAO.
layout(set = 0, binding = 0) uniform sampler2D depth_tex;
layout(location = 0) out vec4 out_color;
layout(push_constant) uniform PC {
    vec4 region;   // x, y, width, height in pixels of this target
    vec4 params;   // radius px, strength, range, bias
    vec4 mode;     // fog full, fade far depth, fade near depth, most darkening
    uvec4 fog;     // 16 bytes: the game's fog factor, far to near (see below)
} pc;

// How much occlusion survives the game's distance fog at this depth.  The
// bytes are its per-vertex fog factor (255 = none, 0 = only fog colour) at 16
// depths evenly spaced in log2 from 2^-17 to 2^-7, sampled each frame by
// ao_fog_sample() in ps2_video.c.  mode.x is the factor at which occlusion is
// at full strength; 0 means no fog data.
float knot(int i) {
    return float((pc.fog[i >> 2] >> ((i & 3) * 8)) & 255u) / 255.0;
}
float through_fog(float d, float full) {
    if (full <= 0.0) return 1.0;
    float x = clamp((log2(d) + 17.0) * 1.5, 0.0, 15.0);   // 15 steps / 10 octaves
    int i = min(int(x), 14);
    return smoothstep(0.0, full, mix(knot(i), knot(i + 1), x - float(i)));
}

float at(vec2 p) {
    vec2 q = clamp(p, pc.region.xy, pc.region.xy + pc.region.zw - 1.0);
    return texelFetch(depth_tex, ivec2(q), 0).r;
}

// How hollow the neighbourhood of p is, 0..1.
float creases(vec2 p, float dc) {
    float range = abs(pc.params.z);
    float occ = 0.0, count = 0.0;
    for (int ring = 0; ring < 3; ring++) {
        float radius = pc.params.x / float(1 << ring);
        for (int k = 0; k < 8; k++) {
            float a = (float(k) + 0.33 * float(ring)) * 3.14159265 / 8.0;
            vec2 v = vec2(cos(a), sin(a)) * radius;
            vec2 o = floor(v + 0.5);
            float d0 = at(p + o), d1 = at(p - o);
            count += 1.0;
            if (d0 <= 0.0 || d1 <= 0.0) continue;
            float r0 = (d0 - dc) / dc, r1 = (d1 - dc) / dc;
            float hollow = 0.5 * (r0 + r1);
            // Ignore silhouettes: a large jump is another object.
            float jump = max(abs(r0), abs(r1));
            float keep = 1.0 - smoothstep(0.5 * range, range, jump);
            // A soft knee instead of a hard clamp: shallow folds between
            // the game's large polygons stay faint.
            float x = max(hollow - pc.params.w, 0.0) * pc.params.y;
            occ += x * x / (x * x + 0.5) * keep;
        }
    }
    return clamp(2.0 * occ / count, 0.0, 1.0);
}

// The factor the scene colour is multiplied by.
float shade(float crease, float dc, float fog_full) {
    // Fade out with distance (smaller depth is farther), where the game's
    // haze would hide such detail.  In log space: depth spans decades.
    float near_enough = smoothstep(log(pc.mode.y), log(pc.mode.z), log(dc));
    // Where the game says there is fog, follow it as well.
    return 1.0 - crease * pc.mode.w * near_enough * through_fog(dc, fog_full);
}

void main() {
    vec2 p = gl_FragCoord.xy;
    float dc = at(p);
    vec3 f = vec3(1.0);
    if (dc > 0.0) {                          // 0 is sky: nothing drawn
        f = vec3(shade(creases(p, dc), dc, pc.mode.x));
    }
    out_color = vec4(f, 1.0);
}
