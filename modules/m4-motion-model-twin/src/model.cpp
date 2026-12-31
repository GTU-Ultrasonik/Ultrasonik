#include "model.hpp"

namespace m4 {

void Model::check() const {
    for (const auto& field : MODEL_FIELDS) {
        double value = this->*field.value;
        if (field.value == &Model::throttle_gain_per_m)
            continue;  // checked below, may be negative
        bool may_be_zero = field.value == &Model::top_gain_rpm;
        if (!std::isfinite(value) || value < 0 || (value == 0 && !may_be_zero))
            throw Error(format("%s must be a positive number, got %g", field.name, value));
    }
    if (!(gain(0) > 0 && gain(1000) > 0)) {
        throw Error(
            format("more throttle must give more air at every height, got throttle_gain %g "
                   "and throttle_gain_per_m %g",
                   throttle_gain, throttle_gain_per_m));
    }
    if (!(bottom_min_rpm < hover_rpm && hover_rpm < bottom_max_rpm)) {
        throw Error(
            format("the hover speed must lie between bottom_min_rpm and bottom_max_rpm "
                   "(%g < %g < %g is false)",
                   bottom_min_rpm, hover_rpm, bottom_max_rpm));
    }
    if (assist_duty[0] != 0 || assist_duty[3] > 1000 ||
        !std::is_sorted(assist_duty.begin(), assist_duty.end())) {
        throw Error("assist_duty_permille needs four rising values from 0 to at most 1000");
    }
}

Ball advance_ball(const Model& model, Ball ball, Blowers from, Blowers to, double dt,
                  const Rig& rig, double max_step) {
    if (dt <= 0)
        return ball;
    const int parts = std::max(1, static_cast<int>(std::ceil(dt / max_step - 1e-9)));
    auto between = [&](double share) {
        return Blowers{from.bottom_rpm + (to.bottom_rpm - from.bottom_rpm) * share,
                       from.top_power + (to.top_power - from.top_power) * share};
    };
    for (int i = 0; i < parts; ++i) {
        ball = rk4_step(model, ball, between(double(i) / parts), between(double(i + 1) / parts),
                        dt / parts);
        if (ball.height <= rig.floor) {
            ball.height = rig.floor;
            ball.velocity = std::max(ball.velocity, 0.0);
        } else if (ball.height >= rig.ceiling) {
            ball.height = rig.ceiling;
            ball.velocity = std::min(ball.velocity, 0.0);
        }
    }
    return ball;
}

void Plant::step(double wanted_rpm, double top_power, double dt) {
    bottom_rpm = std::clamp(wanted_rpm, 0.0, model.bottom_max_rpm);
    const Blowers blowers{bottom_rpm, top_power};
    ball = advance_ball(model, ball, blowers, blowers, dt, rig, 0.002);
}

}  // namespace m4
