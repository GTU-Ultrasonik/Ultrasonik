// The 3D shapes of the twin, as triangles. The window (twin.cpp) and the web twin (twin_wasm.cpp)
// both draw what is made here, so they look the same. No C++ library is used: the web twin has
// none.
#pragma once
#include <stdint.h>

#include "colours.hpp"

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
constexpr Vec UP{0, 1, 0}, FRONT{0, 0, 1};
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
// The direction `angle` round an axis that is FRONT or UP (or the opposite of one).
inline Vec round_axis(Vec axis, float angle) {
    const Vec side = axis.z * axis.z > 0.5f ? Vec{1, 0, 0} : cross(Vec{1, 0, 0}, axis);
    return side * cosine(angle) + cross(axis, side) * sine(angle);
}

// --- Triangles -----------------------------------------------------------------------------------

// What a surface is; shading.hpp draws each kind differently.
enum Kind : uint8_t { SOLID, WOOD, GLASS, HALO, GHOST, LINE, FLASH, PAPER };

struct Paint {
    unsigned rgb;
    float metal = 0, rough = 0.5f, glow = 0;
    Kind kind = SOLID;
};

struct Vertex {
    Vec place;
    int16_t normal[4];   // -32767 to 32767; HALO: the position inside the halo
    uint8_t rgba[4];     // PAPER: the place on it, 0 to 255 along both ways
    uint8_t surface[4];  // metal, rough, glow, kind; LINE and FLASH: glow is how much they cover
    uint8_t light[4];    // how much of the main lamp and of the room's light gets here (bake.hpp);
                         // the third: 255 on the hand (hand.hpp), 0 on everything else
};
static_assert(sizeof(Vertex) == 32, "twin.js and twin.cpp count on this");

inline Vec normal_of(const Vertex& v) {
    return Vec{float(v.normal[0]), float(v.normal[1]), float(v.normal[2])} * (1 / 32767.0f);
}

constexpr unsigned LACQUER = 0x7b7d80, STEEL = 0xc4c6c8;
constexpr Paint SATIN{LACQUER, 0.9f, 0.34f}, CHROME{STEEL, 1, 0.2f};

class Shapes {
public:
    Shapes(Vertex* space, int size) : vertices_(space), size_(size) {}
    int count = 0;
    // Large faces are cut into pieces of this size (mm), because the light is kept per corner.
    float piece = 1e9f;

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
        auto pieces = [&](Vec from, Vec to) {
            const Vec way = to - from;
            return 1 + int(__builtin_sqrtf(dot(way, way)) / piece);
        };
        auto between = [](Vec from, Vec to, float share) {
            return from + (to - from) * share;
        };
        const int across = pieces(a, b), along = pieces(b, c);
        for (int i = 0; i < across; ++i) {
            for (int j = 0; j < along; ++j) {
                Vec place[4], normal[4];
                for (int k = 0; k < 4; ++k) {
                    const float u = float(i + (k == 1 || k == 2)) / across;
                    const float v = float(j + (k >= 2)) / along;
                    place[k] = between(between(a, b, u), between(d, c, u), v);
                    normal[k] = between(between(na, nb, u), between(nd, nc, u), v);
                }
                triangle(place[0], place[1], place[2], normal[0], normal[1], normal[2], paint);
                triangle(place[0], place[2], place[3], normal[0], normal[2], normal[3], paint);
            }
        }
    }

    // A box with rounded edges, turned by `angle` around `around`; its depth lies along `around`.
    void box(Vec centre, Vec size, const Paint& paint, float edge = 0, float angle = 0,
             Vec around = FRONT) {
        const Vec x = round_axis(around, angle), y = cross(around, x), z = around;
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

    void sphere(Vec centre, float radius, const Paint& paint, int rings = 24) {
        const int pieces = 2 * rings;
        auto at = [&](int ring, int i) {
            const float a = TURN / 2 * ring / rings, b = TURN * i / pieces;
            return Vec{sine(a) * cosine(b), -cosine(a), sine(a) * sine(b)};
        };
        for (int ring = 0; ring < rings; ++ring) {
            for (int i = 0; i < pieces; ++i) {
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
        auto place = [&](float x, float y) {
            return centre + Vec{x * radius_x, y * radius_y, 0};
        };
        quad(place(-1, -1), place(1, -1), place(1, 1), place(-1, 1), {-1, -1, 1}, {1, -1, 1},
             {1, 1, 1}, {-1, 1, 1}, paint);
    }

    void corner(Vec place, Vec normal, const Paint& paint) {
        if (count < size_)
            put(place, normal, paint);
    }

    // Four corners whose paint changes from `first` (at a and b) to `last` (at c and d).
    void blend(Vec a, Vec b, Vec c, Vec d, Vec na, Vec nb, const Paint& first, const Paint& last) {
        if (count + 6 > size_)
            return;
        const bool turned = dot(cross(b - a, c - a), na + nb) < 0;
        put(a, na, first);
        turned ? put(c, nb, last) : put(b, nb, first);
        turned ? put(b, nb, first) : put(c, nb, last);
        put(a, na, first);
        turned ? put(d, na, last) : put(c, nb, last);
        turned ? put(c, nb, last) : put(d, na, last);
    }

    // Triangles that were made before, moved up; with `cover` below 1 one sees through them.
    void copy(const Vertex* made, int corners, float up, float cover) {
        if (count + corners > size_)
            return;
        for (int i = 0; i < corners; ++i) {
            Vertex& v = vertices_[count++] = made[i];
            v.place.y += up;
            if (cover >= 1)
                continue;
            const int full = v.surface[3] == FLASH ? v.surface[2] : 255;
            v.surface[2] = static_cast<uint8_t>(full * cover);
            v.surface[3] = FLASH;
        }
    }

    // A flat line facing the z axis; it covers what is behind it by `from` and `to` at its ends.
    void line(Vec a, Vec b, float width, unsigned rgb, float from, float to) {
        const Vec way = b - a;
        const float length = __builtin_sqrtf(dot(way, way));
        if (length < 0.01f)
            return;
        const Vec side = Vec{-way.y, way.x, 0} * (width / 2 / length);
        const Paint first{rgb, 0, 0, from, LINE}, last{rgb, 0, 0, to, LINE};
        if (count + 6 > size_)
            return;
        put(a - side, FRONT, first);
        put(b - side, FRONT, last);
        put(b + side, FRONT, last);
        put(a - side, FRONT, first);
        put(b + side, FRONT, last);
        put(a + side, FRONT, first);
    }

private:
    void put(Vec place, Vec normal, const Paint& paint) {
        auto byte = [](float share) {
            return static_cast<uint8_t>(share * 255 + 0.5f);
        };
        auto wide = [](float share) {
            return static_cast<int16_t>(share * 32767);
        };
        // Neighbouring pieces work out a common corner in different ways; without this rounding
        // light would shine through the cracks between them.
        auto steps = [](float mm) {
            return __builtin_floorf(mm * 128 + 0.5f) / 128;
        };
        vertices_[count++] = {
            {steps(place.x), steps(place.y), steps(place.z)},
            {wide(normal.x), wide(normal.y), wide(normal.z), 0},
            {uint8_t(paint.rgb >> 16), uint8_t(paint.rgb >> 8), uint8_t(paint.rgb), 255},
            {byte(paint.metal), byte(paint.rough), byte(paint.glow), paint.kind},
            {255, 255, 0, 0}};
    }

    Vertex* vertices_;
    int size_;
};

// --- The rig -------------------------------------------------------------------------------------

enum class Shape { BOX, CYLINDER, WHEEL, SPHERE, RING };  // a wheel is the blower's housing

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

// The housing of the blower: a wheel lying flat, with a steel rim around its air inlet on top.
inline void add_blower(Shapes& shapes, const Solid& part) {
    const float r = part.size.x / 2, depth = part.size.y;
    const Vec back = part.centre - UP * (depth / 2);
    const Shapes::Point housing[] = {{0, 0},
                                     {r - 4, 0},
                                     {r, 4},
                                     {r, depth - 4},
                                     {r - 4, depth},
                                     {r * 0.76f, depth},
                                     {r * 0.76f, depth - 12},
                                     {0, depth - 12}};
    shapes.lathe(back, UP, housing, SATIN);
    const Shapes::Point rim[] = {
        {r * 0.72f, depth}, {r * 0.75f, depth + 2}, {r * 0.79f, depth + 2}, {r * 0.81f, depth}};
    shapes.lathe(back, UP, rim, CHROME);
    for (int i = 0; i < 6; ++i) {
        const float a = TURN * (i + 0.5f) / 6;
        shapes.bolt(back + UP * depth + round_axis(UP, a) * (r * 0.89f), UP, 2.4f);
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
        shapes.lathe(part.centre, UP, band, {part.colour, 0, 0.5f, 0.5f});
    }
}

// Everything else that never moves, except the glass.
inline void add_rig(Shapes& shapes, const Solid* parts, int count) {
    constexpr float SIDES[] = {-1, 1}, ROWS[] = {0.04f, 0.5f, 0.96f};  // where the screws are
    for (int i = 0; i < count; ++i) {
        const Solid& part = parts[i];
        const Vec half = part.size * 0.5f;
        shapes.piece = is(part, "rod") ? 90.0f : is(part, "board") ? 20.0f : 30.0f;
        if (is(part, "collar")) {
            add_collar(shapes, part);
        } else if (is(part, "bottom-blower")) {
            add_blower(shapes, part);
        } else if (is(part, "board")) {
            shapes.box(part.centre, part.size, {part.colour, 0, 0.55f, 0, WOOD}, 2);
            for (float y : ROWS)
                for (float x : SIDES)
                    shapes.bolt(
                        part.centre + Vec{x * (half.x - 9), (y - 0.5f) * part.size.y, half.z},
                        FRONT, 3.2f);
        } else if (is(part, "base")) {
            shapes.box(part.centre, part.size, {LACQUER, 0.9f, 0.36f}, 4);
            for (float x : SIDES) {
                for (float z : SIDES) {
                    const Vec place = part.centre + Vec{x * (half.x - 16), 0, z * (half.z - 16)};
                    shapes.bolt(place + UP * half.y, UP, 5);
                    shapes.cylinder(place - UP * (half.y + 12), UP, 11, 12, {0x0b0c0e, 0, 0.8f});
                }
            }
        } else if (is(part, "strip") || is(part, "notch")) {
            shapes.box(part.centre, part.size, {part.colour, 0, 0.35f}, 0.8f);
        } else if (is(part, "led") || part.shape == Shape::SPHERE || part.shape == Shape::RING ||
                   is(part, "tube-inner") || is(part, "tube-outer") || is(part, "handle")) {
            continue;  // drawn by add_glass() and add_moving()
        } else if (part.shape == Shape::BOX) {
            shapes.box(part.centre, part.size, SATIN, 2.5f);
        } else {
            const bool is_rod = is(part, "rod");
            shapes.cylinder(part.centre - UP * half.y, UP, half.x, part.size.y,
                            is_rod ? Paint{LACQUER, 0.9f, 0.26f} : SATIN, 1, is_rod ? 24 : 48);
        }
    }
}

// The paper behind the rig: it lies on the floor, bends upwards and hangs. `u` goes to the right,
// `v` from the front edge to the top.
struct Paper {
    static constexpr float LEFT = -2600, WIDTH = 5200, FRONT_EDGE = 1500, WALL = -430, BEND = 330,
                           TOP = 2300;
    float floor;

    Vec at(float u, float v, Vec& normal) const {
        const float flat = FRONT_EDGE - WALL - BEND, arc = BEND * TURN / 4,
                    wall = TOP - BEND - floor;
        const float x = LEFT + WIDTH * u;
        float way = v * (flat + arc + wall);
        normal = UP;
        if (way < flat)
            return {x, floor, FRONT_EDGE - way};
        way -= flat;
        if (way < arc) {
            const float a = way / BEND;
            normal = {0, cosine(a), sine(a)};
            return Vec{x, floor + BEND, WALL + BEND} - normal * BEND;
        }
        normal = FRONT;
        return {x, floor + BEND + way - arc, WALL};
    }
};
inline Paper paper_under(const Solid* parts, int count) {
    Paper paper{0};
    for (int i = 0; i < count; ++i)
        if (is(parts[i], "base"))
            paper.floor = parts[i].centre.y - parts[i].size.y / 2 - 12;  // under its feet
    return paper;
}
inline void add_paper(Shapes& shapes, const Paper& paper) {
    constexpr int PIECES = 64;
    // How far the paper goes on past its lit part: further than the camera can go (about 20 m away
    // zoomed fully out), so that it never sees past the paper.
    constexpr float BEYOND = 40000;
    // A band of paper from `a` (left) and `b` (right) at `v` to `c` and `d` at `w`.
    auto band = [&](Vec a, Vec b, Vec c, Vec d, Vec n, Vec m, float v, float w) {
        // `u` in 0 to 255; beside the part that bake.hpp lights, the paper goes on as at its border
        auto strip = [&](Vec more_left, Vec more_right, unsigned left, unsigned right) {
            auto paint = [](unsigned u, float way) {
                return Paint{u << 16 | unsigned(way * 255 + 0.5f) << 8, 0, 0, 0, PAPER};
            };
            shapes.corner(a + more_left, n, paint(left, v));
            shapes.corner(b + more_right, n, paint(right, v));
            shapes.corner(c + more_right, m, paint(right, w));
            shapes.corner(a + more_left, n, paint(left, v));
            shapes.corner(c + more_right, m, paint(right, w));
            shapes.corner(d + more_left, m, paint(left, w));
        };
        const Vec whole{Paper::WIDTH, 0, 0}, far{BEYOND, 0, 0};
        strip({0, 0, 0}, {0, 0, 0}, 0, 255);
        strip(far * -1, whole * -1, 0, 0);
        strip(whole, far, 255, 255);
    };
    Vec n, m;
    for (int i = 0; i < PIECES; ++i) {
        const float v = float(i) / PIECES, w = float(i + 1) / PIECES;
        const Vec a = paper.at(0, v, n), b = paper.at(1, v, n), c = paper.at(1, w, m),
                  d = paper.at(0, w, m);
        band(a, b, c, d, n, m, v, w);
    }
    // In front of its edge and above its top the paper goes on too, as at the edge and the top:
    // there the camera would see nothing but black.
    const Vec front_left = paper.at(0, 0, n), front_right = paper.at(1, 0, n);
    const Vec nearer{0, 0, BEYOND};
    band(front_left + nearer, front_right + nearer, front_right, front_left, UP, UP, 0, 0);
    const Vec top_left = paper.at(0, 1, m), top_right = paper.at(1, 1, m);
    const Vec higher{0, BEYOND, 0};
    band(top_left, top_right, top_right + higher, top_left + higher, FRONT, FRONT, 1, 1);
    // Seen from the side, the paper is a long corridor; its far ends are closed, or one would see
    // out at the end. Both faces of each end are drawn: which one is seen depends on the camera.
    const float low = paper.floor, high = Paper::TOP + BEYOND;
    const float front = Paper::FRONT_EDGE + BEYOND, back = Paper::WALL;
    const float ends[] = {Paper::LEFT - BEYOND, Paper::LEFT + Paper::WIDTH + BEYOND};
    for (float x : ends) {
        const unsigned u = x < 0 ? 0 : 255;
        const Vec inward{x < 0 ? 1.0f : -1.0f, 0, 0};
        auto paint = [&](float way) {
            return Paint{u << 16 | unsigned(way * 255 + 0.5f) << 8, 0, 0, 0, PAPER};
        };
        const Vec a{x, low, front}, b{x, low, back}, c{x, high, back}, d{x, high, front};
        const Vec corners[] = {a, b, c, a, c, d, a, c, b, a, d, c};
        for (const Vec& q : corners)
            shapes.corner(q, inward, paint(q.y > low ? 1.0f : 0.0f));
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

// The handle of the phone app's slider; its line is lit while the phone steers.
struct Handle {
    float height;
    bool lit;
};

// What changes from picture to picture.
struct Moving {
    bool has_ball, has_ghost, has_target;
    float ball, ghost, target;      // heights (mm)
    float bottom_angle;             // of the impeller
    int phase;                      // of the game, -1 without one
    long long zone;
    bool in_zone;
    const Handle* handle;  // null without a slider
};

struct Ranges {  // where the solid things, the ghost ball and the halos end
    int solid, ghost, halo;
};

inline void add_impeller(Shapes& shapes, const Solid& blower, float angle) {
    const float r = blower.size.x / 2 * 0.74f;
    const Vec centre = blower.centre + UP * (blower.size.y / 2 - 11);
    constexpr int BLADES = 11;
    for (int i = 0; i < BLADES; ++i) {
        const float a = angle + TURN * i / BLADES;
        shapes.box(centre + round_axis(UP, a) * (r * 0.66f) + UP * 4, {r * 0.56f, 2.2f, 8},
                   {0x55575a, 0.6f, 0.35f}, 0, a + 0.45f, UP);
    }
    shapes.cylinder(centre, UP, r * 0.36f, 10, CHROME, 2, 32);
}

// A cap of brushed metal with grooves for the finger, as on a mixing desk.
inline void add_handle(Shapes& shapes, const Solid& part, const Handle& handle) {
    const Vec centre = part.centre + UP * handle.height, size = part.size;
    shapes.box(centre, size, {0xc2c3c5, 0.45f, 0.42f}, 5);
    constexpr float GROOVES[] = {-0.34f, -0.2f, 0.2f, 0.34f};
    for (float y : GROOVES)
        shapes.box(centre + UP * (y * size.y) + FRONT * (size.z / 2), {size.x * 0.8f, 2, 2},
                   {0x4a4b4d, 0.5f, 0.4f});
    shapes.box(centre, {size.x + 0.8f, 3.2f, size.z + 1.6f},
               {handle.lit ? ORANGE_BALL : 0x2c2d2f, 0, 0.4f, handle.lit ? 0.8f : 0.0f});
}

inline Ranges add_moving(Shapes& shapes, const Solid* parts, int count, const Moving& now) {
    Ranges ranges{};
    int led = 0;
    for (int i = 0; i < count; ++i) {
        const Solid& part = parts[i];
        const float r = part.size.x / 2;
        if (is(part, "bottom-blower"))
            add_impeller(shapes, part, now.bottom_angle);
        if (is(part, "ball") && now.has_ball)
            shapes.sphere({0, now.ball, 0}, r, {part.colour, 0, 0.36f});
        if (is(part, "handle") && now.handle)
            add_handle(shapes, part, *now.handle);
        if (is(part, "target") && now.has_target) {
            const float h = part.size.y / 2;
            const Shapes::Point ring[] = {{r - 2, -h}, {r, -h}, {r, h}, {r - 2, h}, {r - 2, -h}};
            shapes.lathe({0, now.target, 0}, UP, ring, {part.colour, 0, 0.4f, 0.45f});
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
