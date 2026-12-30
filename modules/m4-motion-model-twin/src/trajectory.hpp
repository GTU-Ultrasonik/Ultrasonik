// Trajectory generator: target heights for hold, sine and asymmetric wave.
//
//   target(t) = centre(t) + wave(t)
//
// The centre moves along a smooth step (fifth-order polynomial, at rest at both ends). A wave cycle
// is two half-cosines: a rise from the trough to the peak and a fall to the next trough. Both have
// zero velocity at their ends, so the wave has no corners.
//
// A new centre while the centre still moves to an earlier one (the phone app's slider, the hand
// tracking) takes a shorter step, so the target keeps up with a stream of heights.
//
// Changes never make the target jump:
//  - a new frequency is reached smoothly while the phase keeps counting;
//  - a new amplitude, ratio or wave type waits for the next lowest point;
//  - leaving the wave brings it smoothly to zero;
//  - a change starts only after the last moment already handed out, so sent targets stay true.
//
// A setting the ball cannot follow is refused with a reason: the model gives the largest upward and
// downward acceleration at every velocity, and the motion must stay inside them. A wave must also
// not move faster than the control board moves its target.
//
// Times are seconds on the generator's own clock, heights are mm.
#pragma once
#include "config.hpp"

namespace m4 {

struct Motion {
    double position = 0, velocity = 0, acceleration = 0;
};

// Fifth-order polynomial move from any motion to rest at `target`; constant afterwards.
struct SmoothStep {
    double start = 0, duration = 0, target = 0;
    std::array<double, 6> c{};

    static SmoothStep to_rest(double start, double duration, Motion from, double target);
    double end() const { return start + duration; }
    Motion at(double t) const;
};

struct WaveShape {
    double upper = 0, lower = 0;  // peak above and trough below the centre (mm)
    double rise_share = 0.5;      // part of the period spent rising
    bool operator==(const WaveShape& o) const {
        return upper == o.upper && lower == o.lower && rise_share == o.rise_share;
    }
    bool operator!=(const WaveShape& o) const { return !(*this == o); }
};

// The wave's phase from `start` on: the frequency moves from f0 to f1 within `ramp` seconds.
struct PhasePiece {
    double start = 0, cycles = 0, f0 = 0, f1 = 0, ramp = 0;
    struct Phase {
        double cycles, frequency, frequency_rate;
    };
    Phase at(double t) const;
};

// One stretch of the wave part: at rest, running, or moving smoothly to zero.
struct WavePiece {
    enum Kind { REST, RUN, STOP } kind = REST;
    double start = 0;
    std::vector<PhasePiece> phase;                        // RUN: phase over time
    std::vector<std::pair<long long, WaveShape>> shapes;  // RUN: first cycle of each shape
    SmoothStep stop;                                      // STOP

    WaveShape shape_of(long long cycle) const;
    Motion at(double t) const;
};

struct TargetPoint {
    long long t_ms = 0;
    double height = 0;     // mm
    int feed_forward = 0;  // extra bottom rpm above the hover speed
    int assist = 0;        // top-blower level 0-3
};

struct Decision {
    bool accepted = false;
    Value applied;
    std::string reason;
};

class Trajectory {
public:
    Trajectory(const Config& config, const Model& model);

    Motion sample(double t);      // target at time t; later changes never alter it
    TargetPoint point(double t);  // target height, feed-forward and assist level at time t
    Decision request(double now, const std::string& parameter, const Value& value);
    // Whether the last centre change starts only when the step on its way ends.
    bool centre_waited() const { return centre_waited_; }
    // The setting in force; nothing for an unknown name.
    Value value_of(const std::string& parameter) const;
    void forget_before(double t);

    // Wave cycles counted up to t (a whole number is a trough); -1 without a wave.
    double phase(double t) const;
    const Settings& settings() const { return settings_; }
    const Model& model() const { return model_; }
    const std::vector<double>& events() const { return events_; }  // starts and ends of changes

private:
    struct Helpers {
        double start;
        int top_assist;
        bool feed_forward;
    };

    Settings changed(const std::string& parameter, const Value& value, Value& applied) const;
    std::string problem(const Settings& wanted, double from) const;  // "" when the ball can follow
    void apply(const Settings& wanted, double from);
    void start_wave(const WaveShape& shape, double frequency, double from);
    void stop_wave(double from);
    void move_centre(double target, double from);
    // The step of the centre to `target`. `gentle`: a small step on top of a running wave.
    struct CentreStep {
        SmoothStep step;
        bool gentle;
        bool waited;  // starts when the step on its way ends
    };
    CentreStep centre_step(double target, double from) const;
    double frequency_ramp(const WavePiece& wave, double cycles, double change) const;
    Motion planned(double t) const;  // as sample(), but a later change may still alter it
    double needed_rpm(double t) const;
    int assist_level(double t, double rpm) const;

    Config config_;
    Model model_;
    Settings settings_;
    std::vector<SmoothStep> centre_;
    std::vector<WavePiece> wave_;
    std::vector<Helpers> helpers_;
    std::vector<double> events_;
    double sampled_until_ = 0;      // last moment handed out
    double centre_busy_until_ = 0;  // a quick centre step uses the range a wave would need
    bool centre_waited_ = false;    // the last centre change waits for the step on its way
};

}  // namespace m4
