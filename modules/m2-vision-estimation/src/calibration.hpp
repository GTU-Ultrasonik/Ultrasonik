// From a column of the picture to a height.
//
// The marks on the tube's front (every 100 mm) give the curve height(column), a polynomial of low
// order that also takes care of mild lens distortion. The ball's centre is 23 mm further from the
// camera than the marks, so it looks a little closer to the optical axis; one factor corrects it:
//
//   h_ball(u) = h_axis + (h_marks(u) - h_axis) * (D + d) / D
//
// D: camera to marks, d: 23 mm, h_axis: the height on the optical axis. The marks are looked at
// again while the program runs: when they have moved, the camera has moved, and every height is
// invalid until the next calibration.
#pragma once
#include <optional>

#include "config.hpp"

namespace m2 {

struct Calibration {
    std::vector<double> coeffs;  // highest power first
    std::vector<double> mark_cols, mark_heights_mm;
    double principal_col = 0, parallax_factor = 1, residual_mm = 0;

    double marks_mm(double col) const;
    double to_height(double col) const;
    double to_column(double height_mm) const;  // the other way round, for drawing
    double ball_px_per_mm(double col) const;

    // Throws Error with the reason when the marks do not fit.
    static Calibration fit(const std::vector<double>& mark_cols, const Config& config);
    // A guess from the size that the ball should have (22 px), for showing things without any
    // marks. Its heights are not measurements and must never be sent.
    static Calibration rough(const Config& config);
    // How far the marks are from where this calibration saw them, px; infinite when some are
    // missing.
    double moved_px(const std::vector<double>& found_cols) const;

    void save(const fs::path& file) const;
    static std::optional<Calibration> load(const fs::path& file);  // nothing when missing or broken
};

}  // namespace m2
