// Plant model of the rig: blowers, air and ball (documentation, Section 7.3).
//
//   n_eff = n_bottom + top_gain * top_effect / 1000     effective blower speed (rpm)
//   x     = n_eff / hover_rpm - v / terminal_velocity   relative air speed (1 at hover)
//   dv/dt = g * (x * |x| - 1)                           air pushes up, gravity pulls down
//   dh/dt = v
//
// The bottom blower follows its wanted speed with a first-order lag (tau_bottom). The top blower
// has no speed signal: its effect follows its applied power with a lag too (tau_top).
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

    void check() const;  // throws Error when the numbers make no physical sense

    double top_rpm(double effect) const { return top_gain_rpm * effect / 1000.0; }
    double assist_rpm(int level) const { return top_rpm(assist_duty[level]); }

    double acceleration(double rpm, double velocity) const {
        double x = rpm / hover_rpm - velocity / terminal_velocity;
        return GRAVITY * (x * std::fabs(x) - 1.0);
    }
    // The model solved for the speed: this is the feed-forward.
    double required_rpm(double acceleration, double velocity) const {
        double ratio = 1.0 + acceleration / GRAVITY;
        return hover_rpm *
               (std::copysign(std::sqrt(std::fabs(ratio)), ratio) + velocity / terminal_velocity);
    }
    // Velocity the ball settles at when the blowers hold this speed.
    double steady_velocity(double rpm) const { return terminal_velocity * (rpm / hover_rpm - 1.0); }
    double bottom_after(double rpm, double wanted, double dt) const {
        return wanted + (rpm - wanted) * std::exp(-dt / tau_bottom);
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
};

struct Ball {
    double height = 0, velocity = 0, top_effect = 0;  // mm, mm/s, per mille
};

struct Blowers {
    double bottom_rpm = 0, top_power = 0;  // rpm, per mille
};

// Moves the ball dt seconds with one Runge-Kutta step. The blowers change in a straight line from
// `from` to `to`. Defined here so the compiler can inline it: the fit calls it millions of times.
inline Ball rk4_step(const Model& m, Ball ball, Blowers from, Blowers to, double dt) {
    struct Slope {
        double acceleration, effect;
    };
    auto slope = [&m](double velocity, double effect, Blowers b) {
        return Slope{m.acceleration(b.bottom_rpm + m.top_rpm(effect), velocity),
                     (b.top_power - effect) / m.tau_top};
    };
    const Blowers middle{0.5 * (from.bottom_rpm + to.bottom_rpm),
                         0.5 * (from.top_power + to.top_power)};
    const double half = 0.5 * dt, sixth = dt / 6.0, v1 = ball.velocity;
    Slope k1 = slope(v1, ball.top_effect, from);
    double v2 = v1 + half * k1.acceleration;
    Slope k2 = slope(v2, ball.top_effect + half * k1.effect, middle);
    double v3 = v1 + half * k2.acceleration;
    Slope k3 = slope(v3, ball.top_effect + half * k2.effect, middle);
    double v4 = v1 + dt * k3.acceleration;
    Slope k4 = slope(v4, ball.top_effect + dt * k3.effect, to);
    ball.height += sixth * (v1 + 2 * v2 + 2 * v3 + v4);
    ball.velocity +=
        sixth * (k1.acceleration + 2 * k2.acceleration + 2 * k3.acceleration + k4.acceleration);
    ball.top_effect += sixth * (k1.effect + 2 * k2.effect + 2 * k3.effect + k4.effect);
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
    double bottom_rpm = 0;

    void step(double wanted_rpm, double top_power, double dt);
};

}  // namespace m4
