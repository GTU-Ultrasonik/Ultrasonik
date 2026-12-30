// The hand of the hand tracking: a right hand, palm down, that points at the tube, as M2 wants it
// held.
//
// It is made here from about twenty bones: every bone is a rod with round ends, and neighbours melt
// into each other. distance() says how far a point is from the skin; make() looks for the skin
// in a grid of small cubes and covers it with triangles. That runs once, at the start of the twin;
// afterwards the finished triangles only move up and down.
//
// The hand's own directions: x from the tip of the middle finger to the arm, y up, z to the thumb.
// M2 measures the middle of the fingers' ends; TIP puts exactly that at the height of the hand.
#pragma once
#include "bake.hpp"

namespace m4 {

class HandShape {
public:
    // Where the middle finger ends, seen from the axis of the tube, and how far the arm is turned
    // to the front: in front of the board, clear of the tube and of the LEDs (shading.hpp has the
    // same numbers for its shadow). The back of the hand leans a little to the viewer.
    static constexpr Vec TIP{80, 4, 57};
    static constexpr float TURNED = 0.13f, LEANS = 0.30f;
    // Length from the fingertip to where the sleeve begins, and to where it has faded away (mm).
    static constexpr float SLEEVE = 226, END = 400;

    // Writes the triangles into `space`, for a hand at height 0. `cell`: size of the cubes (mm).
    void make(Vertex* space, int size, float cell) {
        vertices_ = space;
        Shapes shapes(space, size);
        cover_skin(shapes, cell);
        skin_ = shapes.count;
        for (int i = 0; i < skin_; ++i)
            light(space[i]);
        sew_sleeve(shapes);
        all_ = shapes.count;
        for (int i = skin_; i < all_; ++i)
            space[i].light[2] = 255;
    }

    // The hand at a height. `cover` below 1: the hand comes or goes, and one sees through it.
    void add_skin(Shapes& shapes, float height, float cover) const {
        shapes.copy(vertices_, skin_, height, cover);
    }
    void add_sleeve(Shapes& shapes, float height, float cover) const {
        shapes.copy(vertices_ + skin_, all_ - skin_, height, cover);
    }
    int skin() const { return skin_; }
    int all() const { return all_; }

    // From the hand's own directions to those of the rig, for a hand at height 0.
    static Vec direction(Vec d) {
        const float c = cosine(TURNED), s = sine(TURNED), k = cosine(LEANS), l = sine(LEANS);
        const float y = d.y * k - d.z * l, z = d.y * l + d.z * k;
        return {d.x * c - z * s, y, d.x * s + z * c};
    }
    static Vec in_rig(Vec p) { return TIP + direction(p); }
    static Vec in_hand(Vec p) {
        const float c = cosine(TURNED), s = sine(TURNED), k = cosine(LEANS), l = sine(LEANS);
        const Vec d = p - TIP;
        const float z = d.z * c - d.x * s;
        return {d.x * c + d.z * s, d.y * k + z * l, z * k - d.y * l};
    }

    // Distance (mm) from the skin, negative inside; exact only close to it.
    static float distance(Vec p) {
        // Tip, two joints and knuckle of the four fingers: x, y, z and radius.
        constexpr float FINGERS[4][4][4] = {
            {{19, -4, 34, 7.0f}, {37, 0, 33.5f, 7.7f}, {59, 3, 33, 8.7f}, {97, 1, 32, 10.4f}},
            {{8, -3, 10, 7.3f}, {27, 1, 10, 8.0f}, {52, 4, 10, 9.0f}, {93, 2, 10, 10.8f}},
            {{15, -4, -14, 7.0f}, {34, 0, -13, 7.6f}, {58, 3, -12, 8.6f}, {97, 1, -11.5f, 10.3f}},
            {{40, -5, -37, 6.0f}, {55, -2, -35, 6.6f}, {73, 1, -33, 7.5f}, {104, -1, -31, 9.4f}}};
        // Where the bones of the palm begin at the wrist, under each finger.
        constexpr float PALM[4][4] = {
            {166, 2, 16, 15}, {166, 4, 5, 16}, {166, 3, -7, 15.5f}, {166, 1, -17, 14}};
        constexpr float THUMB[4][4] = {
            {74, -8, 66, 7.8f}, {97, -7, 62, 9.4f}, {126, -5, 49, 11.4f}, {160, -2, 20, 15.5f}};

        // The fingers stand apart; towards the knuckles there is skin between them.
        const float web = 1.5f + 11 * limited((p.x - 60) / 28, 0, 1);
        float fingers = 1e9f, palm = 1e9f;
        for (int i = 0; i < 4; ++i) {
            float finger = 1e9f;
            for (int k = 0; k < 3; ++k)
                finger = melt(finger, bone(p, FINGERS[i][k], FINGERS[i][k + 1]), 2.5f);
            // The joints are a little thicker than the bones between them.
            finger = melt(finger, ball(p, FINGERS[i][2], 1.02f), 4);
            fingers = melt(fingers, finger, web);
            palm = melt(palm, bone(p, FINGERS[i][3], PALM[i]), 13);
        }
        float thumb = 1e9f;
        for (int k = 0; k < 3; ++k)
            thumb = melt(thumb, bone(p, THUMB[k], THUMB[k + 1]), 4);
        constexpr float WRIST[3][4] = {{158, 2, 0, 25}, {196, 1, 0, 26}, {290, 0, 0, 34}};
        const float arm =
            melt(bone(p, WRIST[0], WRIST[1], 1.42f), bone(p, WRIST[1], WRIST[2], 1.3f), 10);

        const float hand = melt(melt(palm, thumb, 15), arm, 24);
        return melt(hand, fingers, 7);
    }

private:
    static float smaller_of(float a, float b) { return a < b ? a : b; }
    static float limited(float x, float low, float high) {
        return x < low ? low : x > high ? high : x;
    }
    static float length(Vec v) { return __builtin_sqrtf(dot(v, v)); }

    // The nearer of two skins; where both are about equally near, they flow together within `soft`.
    static float melt(float a, float b, float soft) {
        const float apart = a > b ? a - b : b - a;
        const float h = apart < soft ? (soft - apart) / soft : 0;
        return smaller_of(a, b) - h * h * soft * 0.25f;
    }
    static float ball(Vec p, const float (&joint)[4], float thicker) {
        return length(p - Vec{joint[0], joint[1], joint[2]}) - joint[3] * thicker;
    }
    // A rod with round ends of two radii; `flat` above 1 presses it flat.
    static float bone(Vec p, const float (&a)[4], const float (&b)[4], float flat = 1) {
        const Vec from{a[0], a[1], a[2]}, way = Vec{b[0], b[1], b[2]} - from;
        const float along = limited(dot(p - from, way) / dot(way, way), 0, 1);
        Vec off = p - from - way * along;
        off.y *= flat;
        return length(off) - (a[3] + (b[3] - a[3]) * along);
    }

    // The direction in which the distance grows fastest; its length says how fast.
    static Vec slope(Vec p) {
        constexpr float E = 0.25f;
        return Vec{distance({p.x + E, p.y, p.z}) - distance({p.x - E, p.y, p.z}),
                   distance({p.x, p.y + E, p.z}) - distance({p.x, p.y - E, p.z}),
                   distance({p.x, p.y, p.z + E}) - distance({p.x, p.y, p.z - E})} *
               (0.5f / E);
    }

    // Every cube that the skin passes through gets one corner on it; every edge between two
    // grid points of which one lies inside is crossed by one face, between the four cubes round it.
    static void cover_skin(Shapes& shapes, float cell) {
        constexpr Vec LOW{-6, -40, -58}, HIGH{SLEEVE + 34, 40, 84};
        const int count[3] = {int((HIGH.x - LOW.x) / cell) + 1, int((HIGH.y - LOW.y) / cell) + 1,
                              int((HIGH.z - LOW.z) / cell) + 1};
        auto grid = [&](int i, int j, int k) {
            return LOW + Vec{float(i), float(j), float(k)} * cell;
        };
        struct Corner {
            Vec place, normal;
        };
        auto corner = [&](int i, int j, int k) {
            // The middle of the points where the skin cuts the edges of the cube, then onto it.
            float value[8];
            for (int c = 0; c < 8; ++c)
                value[c] = distance(grid(i + (c & 1), j + (c >> 1 & 1), k + (c >> 2)));
            Vec p{0, 0, 0};
            int cuts = 0;
            for (int c = 0; c < 8; ++c) {
                for (int way = 1; way < 8; way *= 2) {
                    if (c & way || (value[c] < 0) == (value[c | way] < 0))
                        continue;
                    const Vec from{float(c & 1), float(c >> 1 & 1), float(c >> 2)},
                        along{float(way == 1), float(way == 2), float(way == 4)};
                    p = p + from + along * (value[c] / (value[c] - value[c | way]));
                    ++cuts;
                }
            }
            p = grid(i, j, k) + p * (cell / cuts);
            for (int step = 0; step < 2; ++step) {
                const Vec s = slope(p);
                const float off = distance(p) / (dot(s, s) + 1e-6f);
                p = p - s * limited(off, -0.3f * cell, 0.3f * cell);
            }
            return Corner{in_rig(p), direction(unit(slope(p)))};
        };
        const Paint skin{0xc4beb4, 0, 0.66f};
        for (int i = 1; i < count[0]; ++i) {
            for (int j = 1; j < count[1]; ++j) {
                for (int k = 1; k < count[2]; ++k) {
                    const float here = distance(grid(i, j, k));
                    if (here > 2 * cell || here < -2 * cell)
                        continue;
                    for (int axis = 0; axis < 3; ++axis) {
                        const int x = axis == 0, y = axis == 1, z = axis == 2;
                        if ((here < 0) == (distance(grid(i + x, j + y, k + z)) < 0))
                            continue;
                        // The two directions across the edge.
                        const int a[3] = {!x, x, 0}, b[3] = {0, z, !z};
                        const Corner c[4] = {
                            corner(i, j, k), corner(i - a[0], j - a[1], k - a[2]),
                            corner(i - a[0] - b[0], j - a[1] - b[1], k - a[2] - b[2]),
                            corner(i - b[0], j - b[1], k - b[2])};
                        shapes.quad(c[0].place, c[1].place, c[2].place, c[3].place, c[0].normal,
                                    c[1].normal, c[2].normal, c[3].normal, skin);
                    }
                }
            }
        }
    }

    // How much of the main lamp and of the room's light reaches a point of the skin: the fingers
    // and the thumb throw soft shadows on the hand.
    static void light(Vertex& v) {
        const Vec p = in_hand(v.place), n = in_hand(TIP + normal_of(v)), lamp = in_hand(TIP + LAMP);
        float reached = 1, hidden = 0;
        for (float way = 4; way < 90; way += 3 + way * 0.2f)
            reached = smaller_of(reached, 0.5f + 5 * distance(p + n * 1.5f + lamp * way) / way);
        for (float way = 3; way < 26; way *= 1.9f)
            hidden += limited(way - distance(p + n * way), 0, way) / way;
        v.light[0] = uint8_t(255 * limited(reached, 0.05f, 1));
        v.light[1] = uint8_t(255 * limited(1 - 0.24f * hidden, 0.15f, 1));
        v.light[2] = 255;  // has its shadows already: shading.hpp adds none of the hand's
    }

    // A dark sleeve covers the arm and fades to its end, as the ball's flight does on the other
    // side.
    static void sew_sleeve(Shapes& shapes) {
        struct Ring {
            float x, size, cover;
        };
        constexpr Ring RINGS[] = {{SLEEVE + 9, 0.80f, 1},      {SLEEVE + 1, 0.90f, 1},
                                  {SLEEVE, 0.955f, 1},         {SLEEVE + 3, 1, 1},
                                  {SLEEVE + 24, 1.01f, 1},     {SLEEVE + 60, 1.04f, 0.96f},
                                  {SLEEVE + 110, 1.09f, 0.6f}, {END, 1.15f, 0}};
        constexpr int PIECES = 48;
        auto at = [&](const Ring& ring, float angle) {
            return in_rig({ring.x, 31 * ring.size * sine(angle), 41 * ring.size * cosine(angle)});
        };
        for (int r = 0; r + 1 < int(sizeof RINGS / sizeof *RINGS); ++r) {
            const Ring &a = RINGS[r], &b = RINGS[r + 1];
            const float rise = 36 * (b.size - a.size), run = b.x - a.x;
            auto normal = [&](float angle) {
                // Across the ring as on an ellipse; along the arm it leans as the cloth does.
                const Vec out = unit(Vec{0, 41 * sine(angle), 31 * cosine(angle)});
                return direction(unit(out * run + Vec{-rise, 0, 0}));
            };
            for (int i = 0; i < PIECES; ++i) {
                const float u = TURN * i / PIECES, v = TURN * (i + 1) / PIECES;
                const Vec n = normal(u), m = normal(v);
                const Paint first{0x2b2d33, 0, 0.85f, a.cover, FLASH},
                    last{0x2b2d33, 0, 0.85f, b.cover, FLASH};
                shapes.blend(at(a, u), at(a, v), at(b, v), at(b, u), n, m, first, last);
            }
        }
    }

    const Vertex* vertices_ = nullptr;
    int skin_ = 0, all_ = 0;
};

}  // namespace m4
