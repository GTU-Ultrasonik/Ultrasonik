// The texts of the window and the line of time at its lower border. The picture itself shows the
// flight; these few words stand on it without boxes.
#pragma once
#include "raylib.h"
#include "rig.hpp"

namespace m4::panel {

// Sizes are in units of 1/96 inch, so texts are equally large on every screen.
struct Layout {
    float scale;  // pixels per unit
    float width, height;
    Rectangle time;  // the line of time
    Vector2 mouse;
};
Layout layout();
void begin(const Layout& l);  // what follows is in units
void end();

// The heights beside the tube, every 10 cm.
void draw_scale(const Layout& l, const Camera3D& camera, const Sheet& sheet);
// What the rig is doing, and every number.
void draw_values(const Layout& l, const View& view, const std::string& source);
void draw_hint(const Layout& l, const std::string& text, const std::string& more);

// The flight between two moments (ms) with its commands. Returns the moment the user points at with
// the button held.
std::optional<double> draw_time(const Layout& l, const RigData& data, const View& view, double from,
                                double to, double now);
// Two lines left of it: the time, or the state of the connection.
void draw_clock(const Layout& l, const std::string& text, const std::string& more);
// These are true when pressed.
bool play_button(const Layout& l, bool playing);
bool speed_button(const Layout& l, double speed);
bool view_button(const Layout& l, bool close_up);

}  // namespace m4::panel
