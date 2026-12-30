// The 3D picture of the window: the rig in a studio, and the flight of the last seconds behind the
// ball, as a camera with a flashing lamp would take it.
#pragma once
#include "hand.hpp"
#include "model.hpp"
#include "raylib.h"
#include "rig.hpp"

namespace m4 {

// Triangles in the memory of the graphics card.
class Buffer {
public:
    void create(const Vertex* vertices, int count, bool changes);
    void change(const Vertex* vertices, int count);
    void draw(int first, int end) const;

private:
    unsigned array_ = 0, buffer_ = 0;
};

class Scene {
public:
    // Without `with_hand` the hand of the hand tracking is not drawn: the phone app has its slider
    // there.
    Scene(std::vector<Part> parts, const Model& model, bool with_hand = true);
    // `now` is the moment shown, in the time of `data`; `step` the seconds since the last picture.
    // With `fine`, the picture is drawn twice as large and then made smaller: smooth edges, also on
    // a computer without a graphics card.
    void draw(const RigData& data, const View& view, double now, const Camera3D& camera,
              double step, bool fine);
    double middle() const { return (low_ + high_) / 2; }
    double extent() const { return high_ - low_; }
    int draw_calls = 0;
    std::optional<Handle> handle;  // of the phone app's slider

private:
    void bake(std::vector<Vertex>& still);
    void saw_board();
    // `seen`: how many mm the window shows from top to bottom.
    // Lines thinner than `thinnest` would fall into pieces.
    void draw_ways(Shapes& shapes, const RigData& data, double now, float seen,
                   float thinnest) const;
    void draw_flashes(Shapes& shapes, const RigData& data, double now, float seen) const;
    void draw_air(Shapes& shapes, const View& view, double step);
    void draw_level(Shapes& shapes, const View& view, float thinnest) const;

    std::vector<Part> parts_;
    Model model_;
    std::vector<Vertex> moving_, hand_space_;
    HandShape hand_;  // empty without a hand
    Buffer rig_, changing_;
    unsigned paper_ = 0, thin_ = 0, glass_ = 0, solid_ = 0;  // the GPU programs
    RenderTexture2D large_{};
    unsigned paper_light_ = 0, board_ = 0;  // pictures
    float ball_radius_ = 0;
    float board_place_[4] = {};  // left, bottom, width, height of the picture of the wood
    int rig_end_ = 0, marks_end_ = 0, paper_end_ = 0, glass_end_ = 0;
    double low_ = 0, high_ = 0, air_ = 0;
    float bottom_angle_ = 0;
};

}  // namespace m4
