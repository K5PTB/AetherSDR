#version 440

// Christmas edition: snow falling through the spectrum area and settling on
// the FFT trace. Everything is procedural, so the CPU only sends the clock and
// geometry each frame. The trace heights come from the same column texture
// panscope.frag draws from. Emits PREMULTIPLIED color.

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 fragColor;

layout(binding = 1) uniform sampler2D columns;
layout(binding = 2) uniform sampler2D greeting;   // see ChristmasGreeting.h

layout(std140, binding = 0) uniform U {
    vec4 plot;   // width, height (logical px), seconds, device pixel ratio
    vec4 snow;   // columnCount, hasTrace (0/1), settled depth (px), settled 0..1
    vec4 card;   // greeting rect in logical px: x, y, w, h (w = 0: none)
};

// Hash without sine, so every GPU backend draws the same flakes.
vec3 hash3(vec3 p)
{
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.xxy + p.yxx) * p.zyx);
}

// Trace top in logical px, y down.
float traceY(float x)
{
    float t = clamp(x / plot.x, 0.0, 1.0);
    float u = (t * (snow.x - 1.0) + 0.5) / snow.x;
    return (1.0 - clamp(texture(columns, vec2(u, 0.5)).r, 0.0, 1.0)) * plot.y;
}

// Six-armed crystal. q is relative to the flake centre, r its radius.
float crystal(vec2 q, float r, float angle, float aa)
{
    float len = length(q);
    float arms = 1e9;
    for (int k = 0; k < 3; ++k) {
        float a = angle + float(k) * 1.0471976;
        arms = min(arms, abs(q.x * sin(a) - q.y * cos(a)));
    }
    float arm = 1.0 - smoothstep(0.35, 0.35 + aa, arms);
    float tip = 1.0 - smoothstep(r - aa, r, len);
    float core = 1.0 - smoothstep(r * 0.25, r * 0.25 + aa, len);
    return max(arm * tip, core);
}

// One depth layer: a scrolling grid with at most one flake per cell. The sway
// keeps each flake inside its own cell, so no neighbour lookup is needed.
float flakeLayer(vec2 p, float layer, float cell, float speed, float radius,
                 float density, float aa)
{
    float time = plot.z;
    vec2 g = vec2(p.x + layer * 37.0, p.y - time * speed) / cell;
    vec2 id = floor(g);
    vec3 h = hash3(vec3(id, layer * 17.0 + 3.0));
    if (h.z > density) {
        return 0.0;
    }
    float phase = h.x * 6.2831853;
    float r = radius * (0.7 + 0.6 * h.y);
    vec2 centre = vec2(0.5 + 0.22 * (h.y - 0.5)
                           + 0.18 * sin(time * (0.5 + 0.6 * h.x) + phase),
                       0.3 + 0.4 * h.x);
    vec2 q = (fract(g) - centre) * cell;
    if (radius > 2.5) {
        return crystal(q, r, phase + time * 0.35 * (h.y - 0.5), aa);
    }
    return 1.0 - smoothstep(max(r - aa, 0.0), r + aa, length(q));
}

void main()
{
    vec2 p = v_uv * plot.xy;
    float aa = 1.0 / max(plot.w, 1.0);

    // Far to near: small, slow and dim, then large, quick and bright.
    float a = 0.0;
    a = max(a, 0.35 * flakeLayer(p, 1.0, 26.0, 16.0, 0.8, 0.75, aa));
    a = max(a, 0.50 * flakeLayer(p, 2.0, 38.0, 25.0, 1.2, 0.70, aa));
    a = max(a, 0.65 * flakeLayer(p, 3.0, 56.0, 37.0, 1.7, 0.62, aa));
    a = max(a, 0.75 * flakeLayer(p, 5.0, 72.0, 43.0, 2.1, 0.55, aa));
    a = max(a, 0.85 * flakeLayer(p, 4.0, 88.0, 50.0, 4.5, 0.55, aa));

    float behind = 0.0;   // 1 where the trace stands in front of the greeting
    if (snow.y > 0.5) {
        // Average the neighbourhood so the drift bridges noise wiggles, but
        // never sink below the trace itself, so peaks keep their caps. Each
        // neighbour counts for at most 5 px, or a narrow carrier would lift
        // the snow beside it and look wider than it is.
        float here = traceY(p.x);
        float mean = here;
        for (int k = 1; k <= 4; ++k) {
            float dx = float(k) * 2.5;
            mean += clamp(traceY(p.x - dx), here - 5.0, here + 5.0)
                  + clamp(traceY(p.x + dx), here - 5.0, here + 5.0);
        }
        mean /= 9.0;
        float ground = min(here, mean);

        // Falling flakes stop where the snow lies.
        a *= 1.0 - smoothstep(ground - 1.0, ground + 1.0, p.y);

        behind = smoothstep(here - 1.0, here + 1.0, p.y);

        float lumps = 0.75 + 0.18 * sin(p.x * 0.071) + 0.12 * sin(p.x * 0.173 + 1.7);
        float top = ground - snow.z * lumps;
        float cap = smoothstep(top - aa, top + aa, p.y)
                  * (1.0 - smoothstep(here, here + 1.0, p.y));
        a = max(a, 0.85 * cap * clamp(snow.z, 0.0, 1.0));
    } else {
        // No 2D trace (3D view, or no data yet): fade out near the bottom.
        a *= 1.0 - smoothstep(plot.y * 0.8, plot.y, p.y);
    }

    const vec3 white = vec3(0.93, 0.97, 1.0);
    vec4 outc = vec4(0.0);
    if (card.z > 0.5) {
        vec2 c = (p - card.xy) / card.zw;
        if (c.x > 0.0 && c.x < 1.0 && c.y > 0.0 && c.y < 1.0) {
            vec3 g = texture(greeting, c).rgb;
            vec3 ink = g.g > 0.5 ? vec3(0.16, 0.78, 0.30) : vec3(0.93, 0.13, 0.15);
            outc = vec4(ink * g.r, g.r);
            float level = mix(1.1, 0.2, snow.w);
            float cap = smoothstep(level - 0.08, level + 0.08, g.b);
            outc = vec4(white * cap, cap) + outc * (1.0 - cap);
            // Signals tall enough to reach the greeting stay readable.
            outc *= mix(0.95, 0.5, behind);
        }
    }

    // Falling and settled snow passes in front of the greeting.
    fragColor = vec4(white * a, a) + outc * (1.0 - a);
}
