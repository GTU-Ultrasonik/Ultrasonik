#include "model.hpp"

namespace m4 {

void Model::check() const {
    for (const auto& field : MODEL_FIELDS) {
        double value = this->*field.value;
        bool may_be_zero =
            field.value == &Model::top_gain_rpm || field.value == &Model::bottom_min_rpm;
        if (!std::isfinite(value) || value < 0 || (value == 0 && !may_be_zero))
            throw Error(format("%s must be a positive number, got %g", field.name, value));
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
    double wanted = std::clamp(wanted_rpm, 0.0, model.bottom_max_rpm);
    double end_rpm = model.bottom_after(bottom_rpm, wanted, dt);
    ball = advance_ball(model, ball, {bottom_rpm, top_power}, {end_rpm, top_power}, dt, rig, 0.002);
    bottom_rpm = end_rpm;
}

}  // namespace m4
