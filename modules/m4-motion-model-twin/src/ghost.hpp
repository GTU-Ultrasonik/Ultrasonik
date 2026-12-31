// Ghost ball: the height the plant model predicts from the applied blower powers.
//
// Every status message moves the model ball on from the message before it. In between the throttle
// is taken as a straight line: M3 changes it more often than it reports it, so quick changes leave
// a gap of a few millimetres. The prediction starts from the measured height when the ball lifts.
// It starts again after a long silence, after a restart of the control board and when the gap grows
// above reset_gap. No ghost ball while idle or in fault.
//
// The throttle that carries the ball drifts during a flight and the model takes it as constant. The
// ball adds up even a small difference, so the ghost ball would drift away. It therefore learns the
// drift from the gap and closes the gap itself, both with the time constant correction_time. That
// is slow on purpose: what the ball does within a second is still the model's prediction.
#pragma once
#include <deque>
#include <optional>

#include "messages.hpp"

namespace m4 {

using HeightSample = std::pair<long long, double>;  // time (ms), height (mm)

// Slope of a straight line through the samples (mm/s); 0 with fewer than three samples.
double velocity_from_heights(const std::deque<HeightSample>& samples);

class GhostBall {
public:
    GhostBall(const Config& config, const Model& model) : config_(config), model_(model) {}
    // Takes one status; returns the predicted height (mm), or nothing when there is no ghost ball.
    std::optional<double> update(const Status& status);
    // The height a moment (s) after the last status, if the throttle stays as it was.
    std::optional<double> ahead(double dt) const;

    int restarts = 0;
    std::optional<Ball> ball;

private:
    void restart(const Status& status);
    double gap() const;
    Ball flown(double bottom_rpm, double dt) const;

    Config config_;
    Model model_;
    std::optional<Status> last_;
    std::deque<HeightSample> recent_;  // the last heights: they give the velocity
    double drift_ = 0;  // how much faster the real ball rises than the model's (mm/s)
};

}  // namespace m4
