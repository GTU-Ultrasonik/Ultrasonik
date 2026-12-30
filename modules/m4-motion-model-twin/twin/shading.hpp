// How the surfaces of the twin are lit: the text of the GPU programs, shared by the window (OpenGL)
// and the web twin (WebGL). The rig stands in a photographer's studio: grey paper hangs behind it,
// a large lamp shines from the upper left, and narrow ones at the sides draw bright lines on glass
// and metal. bake.hpp works out which points these lamps reach.
#pragma once

namespace m4 {

// Each side puts its own lines before this text: how `place`, `normal`, `paint`, `surface` and
// `light` arrive, and the two functions
//   vec2 paper_light(vec2 at)   the light on the paper, at 0..1 along both ways
//   vec3 board(vec3 p)          colour of the wood
constexpr const char* WOOD_TEXT = R"(
float random(vec2 p) {
    vec3 q = fract(p.xyx * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
float noise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(random(i), random(i + vec2(1.0, 0.0)), f.x),
               mix(random(i + vec2(0.0, 1.0)), random(i + vec2(1.0, 1.0)), f.x), f.y);
}
// A plank as it is sawn from a trunk: the yearly rings are nearly upright cylinders, and the saw
// cuts them at a small angle, which draws the long arches.
vec3 wood(vec3 p) {
    float sway = (noise(vec2(p.y * 0.0021, 3.0)) - 0.5) * 70.0 + (noise(vec2(p.y * 0.009, 9.0)) - 0.5) * 9.0;
    vec2 pith = vec2(p.x - 128.0 - sway, p.z - 22.0 + (p.y - 300.0) * 0.045);
    float radius = length(pith * vec2(1.0, 1.0)) + noise(vec2(p.x * 0.03, p.y * 0.004)) * 5.0;
    float year = radius / 10.0 + noise(vec2(radius * 0.045, 1.0)) * 3.2, part = fract(year);
    float late = smoothstep(0.25, 0.88, part) * (1.0 - smoothstep(0.90, 1.0, part));
    late *= 0.55 + 0.45 * random(vec2(floor(year), 5.0));
    float fibre = noise(vec2((p.x + p.z) * 2.2, p.y * 0.02)) * 0.6 + noise(vec2((p.x + p.z) * 5.5, p.y * 0.05)) * 0.4;
    float pores = smoothstep(0.80, 0.93, noise(vec2((p.x + p.z) * 3.1, p.y * 0.055))) * (1.0 - late * 0.6);
    vec3 c = mix(vec3(0.150, 0.082, 0.046), vec3(0.058, 0.029, 0.016), late * 0.85);
    c *= 0.80 + 0.34 * fibre;
    c *= 1.0 - 0.42 * pores;
    return c * (0.90 + 0.22 * noise(vec2(p.x * 0.012, p.y * 0.0035)));
}
)";

constexpr const char* SHADING = R"(
const vec3 LAMP = vec3(-0.50, 0.60, 0.625);  // direction of the main lamp

// What one sees of a standing lamp from point `o` in direction `d`. The lamp is a lit rectangle at
// `centre`, turned to the rig; a rough surface sees its border blurred.
float standing(vec3 o, vec3 d, vec3 centre, vec2 size, float blur) {
    vec2 to_rig = -normalize(centre.xz);
    float towards = -dot(d.xz, to_rig);
    if (towards < 0.02) return 0.0;
    float t = dot(o.xz - centre.xz, to_rig) / towards;
    vec3 hit = o + d * t - centre;
    float u = abs(dot(hit.xz, vec2(-to_rig.y, to_rig.x))) / size.x, v = abs(hit.y) / size.y;
    float soft = 0.06 + blur * 1.6, high = 0.10 + blur * 0.8;
    return (1.0 - smoothstep(1.0 - soft, 1.0 + soft, u)) * (1.0 - smoothstep(1.0 - high, 1.0 + high, v)) *
           (1.0 - 0.35 * u * u) * smoothstep(0.02, 0.15, towards) / (1.0 + 1.4 * blur);
}
// What one sees looking from o in direction d.
vec3 studio(vec3 o, vec3 d, float blur) {
    vec3 c = mix(vec3(0.016, 0.016, 0.017), vec3(0.050, 0.051, 0.054), smoothstep(-0.7, 0.8, d.y));
    c += vec3(1.00, 0.97, 0.93) * 2.9 * standing(o, d, vec3(-950.0, 720.0, 900.0), vec2(330.0, 640.0), blur);
    c += vec3(0.90, 0.95, 1.00) * 3.2 * standing(o, d, vec3(1250.0, 560.0, 330.0), vec2(110.0, 760.0), blur);
    c += vec3(0.95, 0.97, 1.00) * 3.0 * standing(o, d, vec3(-900.0, 620.0, -620.0), vec2(170.0, 800.0), blur);
    c += vec3(1.00, 0.98, 0.95) * 1.1 * smoothstep(0.86 - 0.5 * blur, 0.99, d.y) / (1.0 + blur);
    return c;
}

// Bright light fades softly to white, as on film; then the screen's own curve, which is nearly a
// square root.
vec3 film(vec3 c) {
    return sqrt(clamp(c * (2.51 * c + 0.03) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0));
}

// The shadow of the flying ball: how close the line from p to the lamp passes by it.
uniform vec4 ball;  // centre and radius; radius 0 without a ball
float ball_shadow(vec3 p) {
    vec3 to = ball.xyz - p;
    float along = dot(to, LAMP);
    if (along < ball.w * 1.2) return 1.0;
    float soft = along * 0.20;
    float miss = length(to - LAMP * along);
    float size = ball.w / max(ball.w, soft);
    return 1.0 - 0.85 * size * size * (1.0 - smoothstep(max(0.0, ball.w - soft), ball.w + soft, miss));
}

// The shadow of the hand (hand.hpp): the lamp's ray to p passes the flat hand at its height, inside
// its outline or beside it.
uniform vec2 hand;  // height; how much of the hand is there, 0 to 1
float hand_shadow(vec3 p) {
    float way = (hand.x - p.y) / LAMP.y;
    if (hand.y <= 0.0 || way <= 0.0) return 1.0;
    vec2 at = (p + LAMP * way).xz - vec2(80.0, 57.0);
    at = vec2(at.x * 0.9916 + at.y * 0.1296, at.y * 0.9916 - at.x * 0.1296);  // along, across
    float soft = 5.0 + way * 0.16, wide = 36.0 + 9.0 * smoothstep(60.0, 130.0, at.x);
    float covered = smoothstep(-soft, soft, at.x) * (1.0 - smoothstep(wide - soft, wide + soft, abs(at.y))) *
                    (1.0 - smoothstep(280.0, 400.0, at.x));
    return 1.0 - 0.85 * hand.y * covered;
}

// The four programs. Each gives the colour of a point, already multiplied by how much it covers what
// is behind it. `surface` holds metal, rough, glow and the kind; kinds are numbered in shapes.hpp.

uniform float dark_side;  // the left part of the picture, in pixels, that is darker for the texts
vec4 shade_paper() {
    vec2 reached = paper_light(paint.rg);  // of the main lamp and of the room
    vec2 off = (place.xy - vec2(40.0, 620.0)) / vec2(820.0, 900.0);
    float pool = 1.0 / (1.0 + dot(off, off) * 0.9);
    pool *= pool;
    float light = reached.x * hand_shadow(place) * (0.10 + 1.25 * pool) + reached.y * (0.10 + 0.34 * pool);
    light *= mix(0.30, 1.0, smoothstep(0.0, 1.0, gl_FragCoord.x / max(dark_side, 1.0)));
    float grain = fract(52.98 * fract(dot(gl_FragCoord.xy, vec2(0.06711, 0.00584)))) - 0.5;
    return vec4(film(vec3(0.085, 0.084, 0.085) * light) + grain * 0.012, 1.0);
}

// Lines in the air, light around the LEDs, and the model's ball, of which one sees the outline.
vec4 shade_thin(vec3 eye) {
    int kind = int(surface.w * 255.0 + 0.5);
    if (kind == 5) return vec4(paint.rgb, 1.0) * surface.z;
    if (kind == 3) {
        float fade = max(0.0, 1.0 - dot(normal.xy, normal.xy));
        return vec4(paint.rgb * fade * fade * fade * 0.5, 0.0);
    }
    float rim = 1.0 - abs(dot(normalize(normal), normalize(eye - place)));
    rim *= rim;
    return vec4(paint.rgb * (0.05 + 0.95 * rim), 0.04 + 0.6 * rim);
}

// Glass is clear in the middle and denser at the rim, where one looks along it.
vec4 shade_glass(vec3 eye) {
    vec3 v = normalize(eye - place), n = normalize(normal);
    if (dot(n, v) < 0.0) n = -n;
    float facing = dot(n, v), away = 1.0 - facing, rim = away * away * away;
    float inside = exp(-pow((facing - 0.39) / 0.035, 2.0));  // where the inner wall bends away
    vec3 c = studio(place, reflect(-v, n), surface.y) * (0.018 + 0.95 * rim * away * away) +
             vec3(0.30, 0.33, 0.34) * (0.16 * rim + 0.10 * inside);
    return vec4(film(c), 0.03 + 0.38 * rim);
}

vec4 shade_solid(vec3 eye) {
    int kind = int(surface.w * 255.0 + 0.5);
    float metal = surface.x, rough = surface.y, glow = surface.z;
    vec3 colour = kind == 1 ? board(place) : paint.rgb * paint.rgb;
    vec3 v = normalize(eye - place), n = normalize(normal);
    // On the hand's outline the normal may look away a little; turned round it would be dark there.
    if (dot(n, v) < 0.0 && light.z < 0.5) n = -n;
    float away = 1.0 - max(dot(n, v), 0.0), edge = away * away * away * away * away;
    vec3 f0 = mix(vec3(0.045), colour, metal);
    vec3 fresnel = f0 + (max(vec3(1.0 - rough), f0) - f0) * edge;
    float direct = max(dot(n, LAMP) * 0.88 + 0.12, 0.0) * light.x * ball_shadow(place + n * 2.0) *
                   max(light.z, hand_shadow(place));
    vec3 around = mix(vec3(0.045, 0.044, 0.042), vec3(0.15, 0.153, 0.160), n.y * 0.5 + 0.5) +
                  vec3(0.16, 0.18, 0.21) * max(dot(n, vec3(0.94, 0.0, 0.34)), 0.0);
    vec3 c = colour * (1.0 - metal) * (around * light.y + vec3(1.16, 1.13, 1.08) * direct) +
             studio(place, reflect(-v, n), rough) * fresnel * (0.25 + 0.75 * light.y);
    if (kind == 6) return vec4(film(c), 1.0) * glow;  // an earlier picture of the ball
    return vec4(mix(film(c), paint.rgb, glow), 1.0);
}
)";

}  // namespace m4
