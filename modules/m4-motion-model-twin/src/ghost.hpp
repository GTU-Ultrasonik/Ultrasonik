// Ghost ball: the height the plant model predicts from the applied blower powers.
//
// Every status message moves the model ball on from the message before it. The motor gets
// the throttle of the new message for the whole time in between. M3 changes the throttle twice as
// often as it reports it, so quick changes leave a gap of a few millimetres. The prediction starts
// again from the measured height when the rig starts, after a long silence, after a restart of the
// control board and when the gap grows above reset_gap. In between the model runs on its own, so
// the gap to the real ball shows how good the model is. No ghost ball while idle or in fault.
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

    int restarts = 0;
    std::optional<Ball> ball;

private:
    void restart(const Status& status);

    Config config_;
    Model model_;
    std::optional<Status> last_;
    std::deque<HeightSample> recent_;  // heights of the last 150 ms: they give the velocity
};

}  // namespace m4
