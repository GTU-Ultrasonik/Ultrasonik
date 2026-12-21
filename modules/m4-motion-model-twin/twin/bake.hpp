// The soft light of the rig's studio, worked out once at the start: how much of the large main lamp
// and of the light from all around reaches each point. Every lamp direction gets a depth picture of
// the rig; a point is lit from there when nothing stands nearer to the lamp. The average over many
// directions gives soft shadows and dark corners, as in a photograph. No C++ library is used: the
// web twin does the same.
#pragma once
#include "shapes.hpp"

namespace m4 {

constexpr Vec LAMP{-0.50f, 0.60f, 0.625f};  // direction of the main lamp; also in shading.hpp

struct LitPoint {
    Vec place, normal;
    float lamp, around;  // sums while baking, 0 to 1 after it
    float most_around;
};

class Bake {
public:
    // `depth` has size * size numbers of space; `reach` is how far the rig goes from `centre`.
    Bake(float* depth, int size, Vec centre, float reach)
        : depth_(depth), size_(size), centre_(centre), reach_(reach) {}

    // Direction `i` of `count`: the first half goes over the main lamp, the rest over the room.
    void light(int i, int count, const Vertex* rig, int corners, LitPoint* points,
               int point_count) {
        const int half = count / 2;
        const bool is_lamp = i < half;
        const int k = is_lamp ? i : i - half;
        const float share = (k + 0.5f) / half, turn = TURN * 0.618034f * k;  // an even spiral
        Vec to_lamp;
        if (is_lamp) {
            const float off = 0.23f * __builtin_sqrtf(share);
            const Vec side = unit(cross(UP, LAMP)), up = cross(LAMP, side);
            to_lamp = unit(LAMP + side * (off * cosine(turn)) + up * (off * sine(turn)));
        } else {
            const float y = -0.15f + 1.13f * share, flat = __builtin_sqrtf(1 - y * y);
            to_lamp = {flat * cosine(turn), y, flat * sine(turn)};
        }
        look_from(to_lamp);
        for (int t = 0; t + 2 < corners; t += 3)
            cover(rig[t].place, rig[t + 1].place, rig[t + 2].place);
        for (int p = 0; p < point_count; ++p) {
            LitPoint& point = points[p];
            const float facing = dot(point.normal, to_lamp);
            if (!is_lamp)
                point.most_around += facing > 0 ? facing : 0;
            if (facing <= 0)
                continue;
            if (reaches(point.place + point.normal * 2.5f))
                (is_lamp ? point.lamp : point.around) += is_lamp ? 1.0f / half : facing;
        }
    }
    static void finish(LitPoint* points, int count) {
        for (int p = 0; p < count; ++p)
            if (points[p].most_around > 0)
                points[p].around /= points[p].most_around;
    }

private:
    struct Dot {
        float x, y, near;
    };
    Dot seen(Vec place) const {
        const Vec from = place - centre_;
        return {(dot(from, side_) / reach_ + 1) * 0.5f * size_,
                (dot(from, up_) / reach_ + 1) * 0.5f * size_, dot(from, to_lamp_)};
    }
    void look_from(Vec to_lamp) {
        to_lamp_ = to_lamp;
        side_ = unit(cross(to_lamp.y * to_lamp.y > 0.95f ? FRONT : UP, to_lamp));
        up_ = cross(to_lamp, side_);
        for (int i = 0; i < size_ * size_; ++i)
            depth_[i] = -1e9f;
    }
    void cover(Vec a, Vec b, Vec c) {
        const Dot p = seen(a), q = seen(b), r = seen(c);
        const float area = (q.x - p.x) * (r.y - p.y) - (r.x - p.x) * (q.y - p.y);
        if (area > -1e-6f && area < 1e-6f)
            return;
        auto least = [](float u, float v, float w) {
            return u < v ? (u < w ? u : w) : (v < w ? v : w);
        };
        auto most = [&](float u, float v, float w) {
            return -least(-u, -v, -w);
        };
        auto inside = [&](float at) {
            return at < 0 ? 0 : at > size_ - 1 ? size_ - 1 : int(at);
        };
        const int left = inside(least(p.x, q.x, r.x)), right = inside(most(p.x, q.x, r.x));
        const int low = inside(least(p.y, q.y, r.y)), high = inside(most(p.y, q.y, r.y));
        for (int y = low; y <= high; ++y) {
            for (int x = left; x <= right; ++x) {
                const float u = x + 0.5f, v = y + 0.5f;
                const float wb = ((u - p.x) * (r.y - p.y) - (r.x - p.x) * (v - p.y)) / area;
                const float wc = ((q.x - p.x) * (v - p.y) - (u - p.x) * (q.y - p.y)) / area;
                if (wb < 0 || wc < 0 || wb + wc > 1)
                    continue;
                const float near = p.near + wb * (q.near - p.near) + wc * (r.near - p.near);
                float& here = depth_[y * size_ + x];
                here = near > here ? near : here;
            }
        }
    }
    bool reaches(Vec place) const {
        const Dot p = seen(place);
        if (p.x < 0 || p.y < 0 || p.x >= size_ || p.y >= size_)
            return true;
        return p.near + 1.5f > depth_[int(p.y) * size_ + int(p.x)];
    }

    float* depth_;
    int size_;
    Vec centre_, to_lamp_{}, side_{}, up_{};
    float reach_;
};

}  // namespace m4
