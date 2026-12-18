// How the surfaces of the twin are lit: the text of the GPU programs, shared by the window (OpenGL)
// and the web twin (WebGL). The rig stands in an imagined photo studio: a dark blue room with two
// tall lamps and one above. Glass, steel and lacquer mirror these lamps, which is what makes them
// look like glass, steel and lacquer.
#pragma once

namespace m4 {

// Each side puts its own lines before this text: how `place`, `normal`, `paint` and `surface`
// arrive, and the function `float lit(vec3 place, vec3 normal)`, which tells how much of the main
// lamp reaches a point (1 without shadows).
constexpr const char* SHADING = R"(
const vec3 LAMP = vec3(-0.4264, 0.6397, 0.6397);  // direction of the main lamp

// A tall lamp standing in direction `lamp` as seen from above; `edge` is where its light ends
// (the cosine of half its width).
float tall(vec2 from, vec2 lamp, float edge, float blur) {
    return smoothstep(edge - 0.012 - blur * 0.8, edge + blur * 0.1, dot(from, lamp));
}
// What one sees looking in direction d; a rough surface sees it blurred.
vec3 room(vec3 d, float blur) {
    vec2 from = normalize(d.xz);
    float level = 1.0 - smoothstep(0.62 - blur * 0.3, 0.86 + blur * 0.3, abs(d.y));
    vec3 c = mix(vec3(0.010, 0.014, 0.022), vec3(0.075, 0.105, 0.155), smoothstep(-0.6, 0.9, d.y));
    c += vec3(1.00, 0.97, 0.92) * tall(from, vec2(-0.8134, 0.5817), 0.966, blur) * level * 2.4 / (1.0 + 2.5 * blur);
    c += vec3(0.62, 0.78, 1.00) * tall(from, vec2(0.9927, 0.1205), 0.987, blur) * level * 1.7 / (1.0 + 2.5 * blur);
    c += vec3(0.55, 0.68, 0.90) * tall(from, vec2(0.3817, -0.9243), 0.955, blur) * level * 0.7;
    c += vec3(0.95, 0.98, 1.00) * smoothstep(0.80 - 0.5 * blur, 0.97, d.y) * 1.3 / (1.0 + blur);
    return c;
}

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
vec3 wood(vec3 colour, vec3 p) {
    float wave = noise(vec2(p.x * 0.018, p.y * 0.0028)) * 9.0;
    float ring = 0.5 + 0.5 * sin((p.x + p.z) * 0.16 + wave * 2.2);
    float fibre = noise(vec2((p.x + p.z) * 1.1, p.y * 0.018));
    return colour * (0.62 + 0.34 * ring * ring + 0.30 * fibre);
}

// Bright light fades softly to white, as on film; then the screen's own curve.
vec3 film(vec3 c) {
    c = c * (2.51 * c + 0.03) / (c * (2.43 * c + 0.59) + 0.14);
    return pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.2));
}

// The colour of a point, already multiplied by how much it covers what is behind it.
vec4 shade(vec3 eye) {
    int kind = int(surface.w * 255.0 + 0.5);
    vec3 colour = pow(paint.rgb, vec3(2.2));
    if (kind == 3) {  // halo
        float fade = max(0.0, 1.0 - dot(normal.xy, normal.xy));
        return vec4(paint.rgb * fade * fade * fade * 0.55, 0.0);
    }
    vec3 v = normalize(eye - place), n = normalize(normal);
    if (dot(n, v) < 0.0) n = -n;
    float facing = dot(n, v), edge = pow(1.0 - facing, 5.0);
    vec3 mirror = room(reflect(-v, n), surface.y);
    if (kind == 2) {  // glass: clear in the middle, denser at the rim, where one looks along it
        float dense = 0.04 + 0.42 * pow(1.0 - facing, 2.2);
        float inside = 1.0 - smoothstep(0.0, 0.05, abs(facing - 0.39));  // rim of the inner wall
        vec3 light = mirror * (0.10 + 0.90 * edge) + vec3(0.22, 0.28, 0.36) * (dense + 0.25 * inside);
        return vec4(film(light) * 0.34, dense);
    }
    if (kind == 4) {  // ghost ball: a bubble of light
        float rim = pow(1.0 - facing, 1.6);
        return vec4(paint.rgb * (0.22 + 0.85 * rim) + mirror * 0.05, 0.22 + 0.45 * rim);
    }
    if (kind == 1) colour = wood(colour, place);
    float metal = surface.x, rough = surface.y, glow = surface.z;
    vec3 f0 = mix(vec3(0.04), colour, metal);
    vec3 fresnel = f0 + (max(vec3(1.0 - rough), f0) - f0) * edge;
    float direct = max(dot(n, LAMP), 0.0);
    if (direct > 0.0) direct *= lit(place, n);
    vec3 around = mix(vec3(0.05, 0.055, 0.07), vec3(0.30, 0.36, 0.46), n.y * 0.5 + 0.5);
    vec3 diffuse = around + vec3(1.60, 1.52, 1.42) * direct +
                   vec3(0.22, 0.30, 0.42) * max(dot(n, vec3(0.80, 0.10, -0.59)), 0.0);
    float shine = pow(max(dot(n, normalize(v + LAMP)), 0.0), exp2(9.0 * (1.0 - rough) + 1.0));
    vec3 light = colour * (1.0 - metal) * diffuse + mirror * fresnel +
                 f0 * shine * direct * (1.0 - rough) * 6.0;
    return vec4(mix(film(light), paint.rgb, glow), 1.0);
}
)";

}  // namespace m4
