// The 3D shapes of the twin, as triangles. The window (twin.cpp) and the web twin (twin_wasm.cpp)
// both draw what is made here, so they look the same. No C++ library is used: the web twin has
// none.
#pragma once
#include <stdint.h>

#include "led_colour.hpp"

namespace m4 {

// --- Small mathematics ---------------------------------------------------------------------------

constexpr float TURN = 6.2831853f;  // a full circle

inline float sine(float x) {
    x -= TURN * __builtin_floorf(x / TURN + 0.5f);  // minus half a turn to half a turn
    if (x > TURN / 4)
        x = TURN / 2 - x;
    if (x < -TURN / 4)
        x = -TURN / 2 - x;
    const float s = x * x;
    return x * (1 + s * (-1 / 6.0f + s * (1 / 120.0f + s * (-1 / 5040.0f + s / 362880))));
}
inline float cosine(float x) {
    return sine(x + TURN / 4);
}

struct Vec {
    float x, y, z;
};
inline Vec operator+(Vec a, Vec b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline Vec operator-(Vec a, Vec b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline Vec operator*(Vec a, float k) {
    return {a.x * k, a.y * k, a.z * k};
}
inline float dot(Vec a, Vec b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline Vec cross(Vec a, Vec b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline Vec unit(Vec a) {
    return a * (1 / __builtin_sqrtf(dot(a, a)));
}

// --- Triangles -----------------------------------------------------------------------------------

// What a surface is; shading.hpp draws each kind differently.
enum Kind : uint8_t { SOLID, WOOD, GLASS, HALO, GHOST };

struct Paint {
    unsigned rgb;
    float metal = 0, rough = 0.5f, glow = 0;
    Kind kind = SOLID;
};

struct Vertex {
    Vec place, normal;  // HALO: the normal holds the position inside the halo, -1 to 1
    uint8_t rgba[4];
    uint8_t surface[4];  // metal, rough, glow (0 to 255), kind
};

constexpr unsigned LACQUER = 0x565d68, STEEL = 0xc9ced6;
constexpr Paint SATIN{LACQUER, 0.88f, 0.36f}, CHROME{STEEL, 1, 0.16f};

class Shapes {
public:
    Shapes(Vertex* space, int size) : vertices_(space), size_(size) {}
    int count = 0;

    void triangle(Vec a, Vec b, Vec c, Vec na, Vec nb, Vec nc, const Paint& paint) {
        if (count + 3 > size_)
            return;
        // The corners run counter-clockwise when seen from outside.
        const bool turned = dot(cross(b - a, c - a), na + nb + nc) < 0;
        put(a, na, paint);
        put(turned ? c : b, turned ? nc : nb, paint);
        put(turned ? b : c, turned ? nb : nc, paint);
    }
    void quad(Vec a, Vec b, Vec c, Vec d, Vec na, Vec nb, Vec nc, Vec nd, const Paint& paint) {
        triangle(a, b, c, na, nb, nc, paint);
        triangle(a, c, d, na, nc, nd, paint);
    }

    // A box with rounded edges, turned by `angle` around the z axis.
    void box(Vec centre, Vec size, const Paint& paint, float edge = 0, float angle = 0) {
        const Vec x{cosine(angle), sine(angle), 0}, y{-x.y, x.x, 0}, z{0, 0, 1};
        const Vec axes[3] = {x, y, z};
        const float half[3] = {size.x / 2, size.y / 2, size.z / 2};
        // Corner of face `i` (looking along `sign`): the face ends `edge` before the box does.
        auto corner = [&](int i, float sign, float u, float v) {
            const int j = (i + 1) % 3, k = (i + 2) % 3;
            return centre + axes[i] * (sign * half[i]) + axes[j] * (u * (half[j] - edge)) +
                   axes[k] * (v * (half[k] - edge));
        };
        for (int i = 0; i < 3; ++i) {
            const int j = (i + 1) % 3, k = (i + 2) % 3;
            for (float s = -1; s <= 1; s += 2) {
                const Vec n = axes[i] * s;
                quad(corner(i, s, -1, -1), corner(i, s, 1, -1), corner(i, s, 1, 1),
                     corner(i, s, -1, 1), n, n, n, n, paint);
                if (edge == 0)
                    continue;
                for (float t = -1; t <= 1; t += 2) {  // the edge to the next face
                    const Vec m = axes[j] * t;
                    quad(corner(i, s, t, -1), corner(i, s, t, 1), corner(j, t, 1, s),
                         corner(j, t, -1, s), n, n, m, m, paint);
                    if (i == 0) {  // each of the eight corners once
                        triangle(corner(0, s, t, -1), corner(1, t, -1, s), corner(2, -1, s, t), n,
                                 m, axes[k] * -1, paint);
                        triangle(corner(0, s, t, 1), corner(1, t, 1, s), corner(2, 1, s, t), n, m,
                                 axes[k], paint);
                    }
                }
            }
        }
    }

    struct Point {
        float radius, along;
    };
    // Turns a profile around an axis, like a lathe: every round part is made this way.
    template <int N>
    void lathe(Vec start, Vec axis, const Point (&profile)[N], const Paint& paint,
               int pieces = 48) {
        const Vec side = unit(cross(axis, axis.x * axis.x < 0.5f ? Vec{1, 0, 0} : Vec{0, 1, 0}));
        const Vec other = cross(axis, side);
        Vec out = side;
        for (int i = 1; i <= pieces; ++i) {
            const float angle = TURN * i / pieces;
            const Vec next = side * cosine(angle) + other * sine(angle);
            for (int p = 0; p + 1 < N; ++p) {
                const Point a = profile[p], b = profile[p + 1];
                const float length = __builtin_sqrtf((b.radius - a.radius) * (b.radius - a.radius) +
                                                     (b.along - a.along) * (b.along - a.along));
                const float outward = (b.along - a.along) / length;
                const Vec rise = axis * ((a.radius - b.radius) / length);
                const Vec n = out * outward + rise, m = next * outward + rise;
                const Vec low = start + axis * a.along, high = start + axis * b.along;
                quad(low + out * a.radius, low + next * a.radius, high + next * b.radius,
                     high + out * b.radius, n, m, m, n, paint);
            }
            out = next;
        }
    }
    // A cylinder whose ends have a small bevel.
    void cylinder(Vec start, Vec axis, float radius, float length, const Paint& paint,
                  float bevel = 1, int pieces = 48) {
        const Point profile[] = {{0, 0},
                                 {radius - bevel, 0},
                                 {radius, bevel},
                                 {radius, length - bevel},
                                 {radius - bevel, length},
                                 {0, length}};
        lathe(start, axis, profile, paint, pieces);
    }
    void bolt(Vec place, Vec axis, float radius) {
        const Point profile[] = {
            {radius, 0}, {radius, radius * 0.7f}, {radius * 0.7f, radius}, {0, radius * 1.05f}};
        lathe(place, axis, profile, CHROME, 10);
    }

    void sphere(Vec centre, float radius, const Paint& paint) {
        constexpr int RINGS = 20, PIECES = 40;
        auto at = [](int ring, int i) {
            const float a = TURN / 2 * ring / RINGS, b = TURN * i / PIECES;
            return Vec{sine(a) * cosine(b), -cosine(a), sine(a) * sine(b)};
        };
        for (int ring = 0; ring < RINGS; ++ring) {
            for (int i = 0; i < PIECES; ++i) {
                const Vec n[4] = {at(ring, i), at(ring, i + 1), at(ring + 1, i + 1),
                                  at(ring + 1, i)};
                quad(centre + n[0] * radius, centre + n[1] * radius, centre + n[2] * radius,
                     centre + n[3] * radius, n[0], n[1], n[2], n[3], paint);
            }
        }
    }

    // Light around a lamp: a flat patch facing the z axis that fades towards its border.
    void halo(Vec centre, float radius_x, float radius_y, unsigned rgb) {
        const Paint paint{rgb, 0, 0, 1, HALO};
        auto corner = [&](float x, float y) {
            return Vertex{centre + Vec{x * radius_x, y * radius_y, 0}, {x, y, 1}, {}, {}};
        };
        const Vertex a = corner(-1, -1), b = corner(1, -1), c = corner(1, 1), d = corner(-1, 1);
        quad(a.place, b.place, c.place, d.place, a.normal, b.normal, c.normal, d.normal, paint);
    }

private:
    void put(Vec place, Vec normal, const Paint& paint) {
        auto byte = [](float share) {
            return static_cast<uint8_t>(share * 255 + 0.5f);
        };
        vertices_[count++] = {
            place,
            normal,
            {uint8_t(paint.rgb >> 16), uint8_t(paint.rgb >> 8), uint8_t(paint.rgb), 255},
            {byte(paint.metal), byte(paint.rough), byte(paint.glow), paint.kind}};
    }

    Vertex* vertices_;
    int size_;
};

// --- The rig -------------------------------------------------------------------------------------

enum class Shape { BOX, CYLINDER, WHEEL, SPHERE, RING };  // a wheel is a cylinder lying on its side

// A part of the rig as build_rig() (rig.cpp) places it: full width, height and depth in mm.
struct Solid {
    const char* name;
    Shape shape;
    Vec centre, size;
    unsigned colour;
};

inline bool is(const Solid& part, const char* name) {
    const char* a = part.name;
    while (*a && *a == *name) {
        ++a;
        ++name;
    }
    return *a == *name;
}

constexpr Vec UP{0, 1, 0}, FRONT{0, 0, 1};

// A black ring that holds one end of the tube: two flanges, cooling slots and bolts.
inline void add_collar(Shapes& shapes, const Solid& part) {
    const float r = part.size.x / 2, h = part.size.y;
    const Vec low = part.centre - UP * (h / 2);
    const float flange = h * 0.13f;
    shapes.cylinder(low, UP, r, flange, SATIN);
    shapes.cylinder(low + UP * (h - flange), UP, r, flange, SATIN);
    shapes.cylinder(low + UP * flange, UP, r * 0.88f, h - 2 * flange, SATIN, 0.5f);
    constexpr int SLOTS = 44, BOLTS = 8;
    for (int i = 0; i < SLOTS; ++i) {
        const float a = TURN * i / SLOTS;
        const Vec out{cosine(a), 0, sine(a)};
        shapes.box(low + UP * (flange + h * 0.1f) + out * (r * 0.93f), {1.6f, h * 0.2f, 1.6f},
                   SATIN);
    }
    for (int i = 0; i < BOLTS; ++i) {
        const float a = TURN * (i + 0.5f) / BOLTS;
        const Vec out{cosine(a), 0, sine(a)};
        shapes.bolt(low + UP * h + out * (r * 0.9f), UP, r * 0.07f);
        shapes.bolt(low + UP * (h * 0.62f) + out * (r * 0.875f), out, r * 0.07f);
    }
}

// The housing of a blower: a wheel with a steel rim around its air inlet.
inline void add_blower(Shapes& shapes, const Solid& part) {
    const float r = part.size.x / 2, depth = part.size.z;
    const Vec back = part.centre - FRONT * (depth / 2);
    const Shapes::Point housing[] = {{0, 0},
                                     {r - 4, 0},
                                     {r, 4},
                                     {r, depth - 4},
                                     {r - 4, depth},
                                     {r * 0.76f, depth},
                                     {r * 0.76f, depth - 12},
                                     {0, depth - 12}};
    shapes.lathe(back, FRONT, housing, SATIN);
    const Shapes::Point rim[] = {
        {r * 0.72f, depth}, {r * 0.75f, depth + 2}, {r * 0.79f, depth + 2}, {r * 0.81f, depth}};
    shapes.lathe(back, FRONT, rim, CHROME);
    for (int i = 0; i < 6; ++i) {
        const float a = TURN * (i + 0.5f) / 6;
        shapes.bolt(back + FRONT * depth + Vec{cosine(a), sine(a), 0} * (r * 0.89f), FRONT, 2.4f);
    }
}

// The height marks on the tube. They come first, so that the shadows can be drawn without them:
// their thin lines would look like scratches on the ball.
inline void add_marks(Shapes& shapes, const Solid* parts, int count) {
    for (int i = 0; i < count; ++i) {
        const Solid& part = parts[i];
        if (!is(part, "mark"))
            continue;
        const float r = part.size.x / 2, h = part.size.y / 2;
        const Shapes::Point band[] = {{r, -h}, {r, h}};
        shapes.lathe(part.centre, UP, band, {part.colour, 0, 0.5f, 0.35f});
    }
}

// Everything else that never moves, except the glass.
inline void add_rig(Shapes& shapes, const Solid* parts, int count) {
    constexpr float SIDES[] = {-1, 1}, ROWS[] = {0.04f, 0.5f, 0.96f};  // where the screws are
    for (int i = 0; i < count; ++i) {
        const Solid& part = parts[i];
        const Vec half = part.size * 0.5f;
        if (is(part, "collar")) {
            add_collar(shapes, part);
        } else if (is(part, "bottom-blower") || is(part, "top-blower")) {
            add_blower(shapes, part);
        } else if (is(part, "board")) {
            shapes.box(part.centre, part.size, {part.colour, 0, 0.55f, 0, WOOD}, 2);
            for (float y : ROWS)
                for (float x : SIDES)
                    shapes.bolt(
                        part.centre + Vec{x * (half.x - 9), (y - 0.5f) * part.size.y, half.z},
                        FRONT, 3.2f);
        } else if (is(part, "base")) {
            shapes.box(part.centre, part.size, {LACQUER, 0.88f, 0.3f}, 4);
            for (float x : SIDES) {
                for (float z : SIDES) {
                    const Vec place = part.centre + Vec{x * (half.x - 16), 0, z * (half.z - 16)};
                    shapes.bolt(place + UP * half.y, UP, 5);
                    shapes.cylinder(place - UP * (half.y + 12), UP, 11, 12, {0x0b0c0e, 0, 0.8f});
                }
            }
        } else if (is(part, "strip")) {
            shapes.box(part.centre, part.size, {part.colour, 0, 0.35f}, 0.8f);
        } else if (is(part, "led") || part.shape == Shape::SPHERE || part.shape == Shape::RING ||
                   is(part, "tube-inner") || is(part, "tube-outer")) {
            continue;  // drawn by add_glass() and add_moving()
        } else if (part.shape == Shape::BOX) {
            shapes.box(part.centre, part.size, SATIN, 2.5f);
        } else {
            shapes.cylinder(part.centre - UP * half.y, UP, half.x, part.size.y,
                            is(part, "rod") ? Paint{LACQUER, 0.88f, 0.24f} : SATIN);
        }
    }
}

// The glass tube. Its outer wall is enough: the shader draws the rim of the inner one.
inline void add_glass(Shapes& shapes, const Solid* parts, int count) {
    for (int i = 0; i < count; ++i) {
        const Solid& part = parts[i];
        if (!is(part, "tube-outer"))
            continue;
        const Shapes::Point wall[] = {{part.size.x / 2, -part.size.y / 2},
                                      {part.size.x / 2, part.size.y / 2}};
        shapes.lathe(part.centre, UP, wall, {part.colour, 0, 0.04f, 0, GLASS}, 72);
    }
}

// What changes from picture to picture.
struct Moving {
    bool has_ball, has_ghost, has_target;
    float ball, ghost, target;      // heights (mm)
    float bottom_angle, top_angle;  // of the two impellers
    int phase;                      // of the game, -1 without one
    long long zone;
    bool in_zone;
};

struct Ranges {  // where the solid things, the ghost ball and the halos end
    int solid, ghost, halo;
};

inline void add_impeller(Shapes& shapes, const Solid& blower, float angle) {
    const float r = blower.size.x / 2 * 0.74f;
    const Vec centre = blower.centre + FRONT * (blower.size.z / 2 - 11);
    constexpr int BLADES = 11;
    for (int i = 0; i < BLADES; ++i) {
        const float a = angle + TURN * i / BLADES;
        const Vec out{cosine(a), sine(a), 0};
        shapes.box(centre + out * (r * 0.66f) + FRONT * 4, {r * 0.56f, 2.2f, 8},
                   {0x8d96a3, 0.8f, 0.3f}, 0, a + 0.45f);
    }
    shapes.cylinder(centre, FRONT, r * 0.36f, 10, CHROME, 2, 32);
}

inline Ranges add_moving(Shapes& shapes, const Solid* parts, int count, const Moving& now) {
    Ranges ranges{};
    int led = 0;
    for (int i = 0; i < count; ++i) {
        const Solid& part = parts[i];
        const float r = part.size.x / 2;
        if (is(part, "bottom-blower"))
            add_impeller(shapes, part, now.bottom_angle);
        if (is(part, "top-blower"))
            add_impeller(shapes, part, now.top_angle);
        if (is(part, "ball") && now.has_ball)
            shapes.sphere({0, now.ball, 0}, r, {part.colour, 0, 0.32f});
        if (is(part, "target") && now.has_target) {
            const float h = part.size.y / 2;
            const Shapes::Point ring[] = {{r - 2, -h}, {r, -h}, {r, h}, {r - 2, h}, {r - 2, -h}};
            shapes.lathe({0, now.target, 0}, UP, ring, {part.colour, 0, 0.4f, 1});
        }
        if (is(part, "led")) {
            const unsigned light = led_colour(now.phase, now.zone, now.in_zone, led++ / 8);
            shapes.box(part.centre, part.size, {light, 0, 0.3f, now.phase < 0 ? 0.0f : 1.0f});
        }
    }
    ranges.solid = shapes.count;
    for (int i = 0; i < count; ++i)
        if (is(parts[i], "ghost") && now.has_ghost)
            shapes.sphere({0, now.ghost, 0}, parts[i].size.x / 2,
                          {parts[i].colour, 0, 0.2f, 0, GHOST});
    ranges.ghost = shapes.count;
    led = 0;
    for (int i = 0; i < count; ++i) {
        if (!is(parts[i], "led"))
            continue;
        const unsigned light = led_colour(now.phase, now.zone, now.in_zone, led++ / 8);
        if (now.phase >= 0 && light != DIM_LED)
            shapes.halo(parts[i].centre + FRONT * 4, 20, 20, light);
    }
    ranges.halo = shapes.count;
    return ranges;
}

}  // namespace m4
