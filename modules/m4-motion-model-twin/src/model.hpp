// Plant model of the rig: blowers, air and ball (documentation, Section 7.3).
//
//   n_eff = bottom_effect + top_gain * top_effect / 1000   effective blower speed (rpm)
//   air   = 1 + throttle_gain * (n_eff / hover_rpm - 1)    air speed, 1 carries the ball
//   x     = air - v / terminal_velocity - loss(v)          air speed the ball feels
//   dv/dt = g * (x * |x| - 1)                              air pushes up, gravity pulls down
//   dh/dt = v
//
// With throttle_gain 1 and no loss this is the textbook: the air is proportional to the throttle.
// On the rig 1 % more throttle gives about 0.4 % more air, and a moving ball, up or down, gets less
// air, with the square of its speed (moving_loss): it fills most of the tube and probably pushes
// the air like a piston. Below bottom_min_rpm the air falls in a straight line to 0 at throttle 0.
//
// The brushless motor below the ball has no speed signal: M1 reports the throttle it applies, in
// the contract's rpm field. Its effect on the air follows that throttle with a first-order lag
// (tau_bottom). The top blower's effect follows its applied power with a lag too (tau_top).
#pragma once
#include <array>

#include "common.hpp"

namespace m4 {

constexpr double GRAVITY = 9806.65;  // mm/s^2

struct Model {
    // Textbook values, used until a model file fitted to the rig exists.
    double hover_rpm = 3000;          // bottom speed that holds the ball still
    double terminal_velocity = 1500;  // air speed that holds the ball still (mm/s)
    double tau_bottom = 0.10;         // lag of the bottom blower (s)
    double top_gain_rpm = 600;        // top blower at full power, as bottom rpm
    double tau_top = 0.30;            // lag of the top blower (s)
    double bottom_min_rpm = 1000;     // lowest steady bottom speed
    double bottom_max_rpm = 4500;     // highest bottom speed allowed
    std::array<int, 4> assist_duty{0, 400, 700, 1000};  // top power at levels 0-3 (per mille)
    double throttle_gain = 1;  // change of the air / change of the throttle, both relative
    double moving_loss = 0;    // share of the air that a ball loses at 1 m/s

    void check() const;  // throws Error when the numbers make no physical sense

    double top_rpm(double effect) const { return top_gain_rpm * effect / 1000.0; }
    double assist_rpm(int level) const { return top_rpm(assist_duty[level]); }

    // Air speed at the ball; 1 carries it.
    double air(double rpm) const {
        if (rpm >= bottom_min_rpm)
            return 1.0 + throttle_gain * (rpm / hover_rpm - 1.0);
        return rpm / bottom_min_rpm * (1.0 + throttle_gain * (bottom_min_rpm / hover_rpm - 1.0));
    }
    // The flights show the loss up to 1 m/s; above that it stays as it is there.
    double loss(double velocity) const {
        return moving_loss * std::min(1e-6 * velocity * velocity, 1.0);
    }
    double acceleration(double rpm, double velocity) const {
        double x = air(rpm) - velocity / terminal_velocity - loss(velocity);
        return GRAVITY * (x * std::fabs(x) - 1.0);
    }
    // The model solved for the speed: this is the feed-forward.
    double required_rpm(double acceleration, double velocity) const {
        const double ratio = 1.0 + acceleration / GRAVITY;
        const double needed = std::copysign(std::sqrt(std::fabs(ratio)), ratio) +
                              velocity / terminal_velocity + loss(velocity);
        const double least = air(bottom_min_rpm);
        if (needed >= least)
            return hover_rpm * (1.0 + (needed - 1.0) / throttle_gain);
        return bottom_min_rpm * needed / least;
    }
    // Velocity the ball settles at when the blowers hold this speed: v / terminal_velocity +
    // loss(v) is then what the air has above 1.
    double steady_velocity(double rpm) const {
        const double lift = air(rpm) - 1.0, b = 1.0 / terminal_velocity;
        const double root = b * b + 4e-6 * moving_loss * lift;
        const double v = root < 0 ? 0 : 2.0 * lift / (b + std::sqrt(root));
        if (root < 0 || std::fabs(v) > 1000)  // there the loss does not grow any more
            return terminal_velocity * (lift - moving_loss);
        return v;
    }
};

// The numbers of the model with their names in the model file.
struct ModelField {
    const char* name;
    double Model::*value;
};
inline constexpr ModelField MODEL_FIELDS[] = {
    {"hover_rpm", &Model::hover_rpm},
    {"terminal_velocity_mm_s", &Model::terminal_velocity},
    {"tau_bottom_s", &Model::tau_bottom},
    {"top_gain_rpm", &Model::top_gain_rpm},
    {"tau_top_s", &Model::tau_top},
    {"bottom_min_rpm", &Model::bottom_min_rpm},
    {"bottom_max_rpm", &Model::bottom_max_rpm},
    {"throttle_gain", &Model::throttle_gain},
    {"moving_loss_at_1_m_s", &Model::moving_loss},
};

struct Ball {
    double height = 0, velocity = 0;  // mm, mm/s
    double top_effect = 0;            // per mille, top power behind its lag
    double bottom_effect = 0;         // rpm, throttle behind its lag
};

struct Blowers {
    double bottom_rpm = 0, top_power = 0;  // rpm, per mille
};

// Moves the ball dt seconds with one Runge-Kutta step. The blowers change in a straight line from
// `from` to `to`. Defined here so the compiler can inline it: the fit calls it millions of times.
inline Ball rk4_step(const Model& m, Ball ball, Blowers from, Blowers to, double dt) {
    struct Slope {
        double acceleration, top, bottom;
    };
    auto slope = [&m](double velocity, double top, double bottom, Blowers b) {
        return Slope{m.acceleration(bottom + m.top_rpm(top), velocity),
                     (b.top_power - top) / m.tau_top, (b.bottom_rpm - bottom) / m.tau_bottom};
    };
    const Blowers middle{0.5 * (from.bottom_rpm + to.bottom_rpm),
                         0.5 * (from.top_power + to.top_power)};
    const double half = 0.5 * dt, sixth = dt / 6.0;
    const double v1 = ball.velocity, top = ball.top_effect, bottom = ball.bottom_effect;
    Slope k1 = slope(v1, top, bottom, from);
    double v2 = v1 + half * k1.acceleration;
    Slope k2 = slope(v2, top + half * k1.top, bottom + half * k1.bottom, middle);
    double v3 = v1 + half * k2.acceleration;
    Slope k3 = slope(v3, top + half * k2.top, bottom + half * k2.bottom, middle);
    double v4 = v1 + dt * k3.acceleration;
    Slope k4 = slope(v4, top + dt * k3.top, bottom + dt * k3.bottom, to);
    ball.height += sixth * (v1 + 2 * v2 + 2 * v3 + v4);
    ball.velocity +=
        sixth * (k1.acceleration + 2 * k2.acceleration + 2 * k3.acceleration + k4.acceleration);
    ball.top_effect += sixth * (k1.top + 2 * k2.top + 2 * k3.top + k4.top);
    ball.bottom_effect += sixth * (k1.bottom + 2 * k2.bottom + 2 * k3.bottom + k4.bottom);
    return ball;
}

struct Rig {
    double floor = 20, ceiling = 980;  // lowest and highest height of the ball's centre (mm)
};

// Moves the ball dt seconds in steps of at most max_step and keeps it between the grilles.
Ball advance_ball(const Model&, Ball, Blowers from, Blowers to, double dt, const Rig&,
                  double max_step);

// The whole plant for simulations: it stands in for the real rig.
struct Plant {
    Model model;
    Rig rig;
    Ball ball;
    double bottom_rpm = 0;  // the throttle M1 applies

    void step(double wanted_rpm, double top_power, double dt);
};

}  // namespace m4
