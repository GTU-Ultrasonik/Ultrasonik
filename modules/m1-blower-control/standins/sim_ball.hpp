// A simulated ball in the tube for the ball plan of the characterization tool (S level only).
//
// It plays M2: given every fan_state of the virtual board it moves a 40 mm ball with the textbook model the project
// uses (Section 6.3, M4's plant model). The air pushes the ball up with a force that grows with the square of its
// speed relative to the ball,
//
//     a = g * (x * |x| - 1),    x = rpm / hover_rpm + top_gain * top_power - v / v_terminal
//
// and the ball rests on the bottom grille and stops at the top grille. The numbers are placeholders, not
// measurements; the tests only need a ball that floats, rises and sinks.
#pragma once

#include <algorithm>
#include <cmath>
#include <random>

#include "characterize.hpp"

namespace m1 {

class SimBall : public HeightSource {
public:
    explicit SimBall(double hover_rpm = 3000, double v_terminal_mm_s = 2500, double top_gain = 0.06)
        : hover_(hover_rpm), terminal_(v_terminal_mm_s), top_gain_(top_gain) {}

    Height now(const FanState& s) override {
        const double dt = s.t_s - t_;
        if (known_ && dt > 0 && dt < 0.1)
            for (int i = 0; i < 10; ++i)  // 1 ms steps inside one 10 ms sample
                step(s, dt / 10);
        t_ = s.t_s;
        known_ = true;
        return std::round((height_ + noise_(random_)) * 10) / 10;
    }

private:
    void step(const FanState& s, double dt) {
        const double x = s.rpm / hover_ + top_gain_ * s.top_pm / 1000.0 - speed_ / terminal_;
        speed_ += 9810.0 * (x * std::fabs(x) - 1.0) * dt;
        height_ += speed_ * dt;
        if (height_ <= FLOOR_MM) {
            height_ = FLOOR_MM;
            speed_ = std::max(0.0, speed_);
        } else if (height_ >= CEILING_MM) {
            height_ = CEILING_MM;
            speed_ = std::min(0.0, speed_);
        }
    }

    static constexpr double FLOOR_MM = 20, CEILING_MM = 980;
    double hover_, terminal_, top_gain_;
    double height_ = FLOOR_MM, speed_ = 0, t_ = 0;
    bool known_ = false;
    std::mt19937 random_{1};
    std::normal_distribution<double> noise_{0.0, 0.5};
};

}  // namespace m1
