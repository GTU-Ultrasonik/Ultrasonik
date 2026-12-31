#include "trajectory.hpp"

namespace m4 {
namespace {

const double PI = std::acos(-1.0);
constexpr double STRETCH = 1.15;
constexpr double LONGEST_STOP_S = 30, STOP_SEARCH_S = 0.01;
// Largest velocity and acceleration of a smooth step over distance 1 in time 1, and the largest
// slope of the frequency ramp.
const double STEP_VELOCITY = 1.875, STEP_ACCELERATION = 5.7735, RAMP_SLOPE = 1.5;

// --- Can the ball follow a motion? ---------------------------------------------------------------

constexpr int SAMPLES = 65;  // along one half-cosine or smooth step
using Curve = std::array<Motion, SAMPLES>;

// Blower speeds a motion may use.
struct Window {
    double low_rpm, high_rpm;
};

int max_assist_level(int setting) {
    return std::clamp(round_half_up(3.0 * setting / 1000.0), 0, 3);
}

// `share` of the speed range below and above hover; the rest is kept for the height controller.
Window speed_window(const Model& m, double share, int assist_setting = 0) {
    double highest = m.bottom_max_rpm + m.assist_rpm(max_assist_level(assist_setting));
    return {m.hover_rpm - share * (m.hover_rpm - m.bottom_min_rpm),
            m.hover_rpm + share * (highest - m.hover_rpm)};
}

// Finds the worst moment of a motion; "" when the ball can follow all of it.
std::string cannot_follow(const Model& m, Window window, const Curve& curve) {
    double worst = 0, limit = 0;
    const Motion* at = nullptr;
    bool upward = false;
    for (bool up : {true, false}) {
        for (const Motion& p : curve) {
            double allowed = m.acceleration(up ? window.high_rpm : window.low_rpm, p.velocity);
            double beyond = up ? p.acceleration - allowed : allowed - p.acceleration;
            if (beyond > worst) {
                worst = beyond;
                limit = allowed;
                at = &p;
                upward = up;
            }
        }
    }
    if (!at)
        return "";
    return format(
        "needs an acceleration of %+.0f mm/s^2 while moving at %+.0f mm/s; the largest %s "
        "acceleration of the model there is %+.0f mm/s^2",
        at->acceleration, at->velocity, upward ? "upward" : "downward", limit);
}

Curve half_cosine(double distance, double rate) {
    static const Curve unit = [] {
        Curve c;
        for (int i = 0; i < SAMPLES; ++i) {
            double angle = PI * i / (SAMPLES - 1);
            c[i] = {0, PI / 2 * std::sin(angle), PI * PI / 2 * std::cos(angle)};
        }
        return c;
    }();
    Curve curve = unit;
    for (Motion& p : curve) {
        p.velocity *= distance * rate;
        p.acceleration *= distance * rate * rate;
    }
    return curve;
}

Curve samples_of(const SmoothStep& step) {
    Curve curve;
    for (int i = 0; i < SAMPLES; ++i)
        curve[i] = step.at(step.start + step.duration * i / (SAMPLES - 1));
    return curve;
}

// Lowest and highest height of a step from time t on. Steps are planned and checked to this much.
constexpr double SPAN_ACCURACY = 0.1;  // mm
struct Span {
    double low, high;
};
Span span_from(const SmoothStep& step, double t) {
    Span span{step.target, step.target};
    const double first = std::max(t, step.start);
    for (int i = 0; i < SAMPLES && first < step.end(); ++i) {
        double h = step.at(first + (step.end() - first) * i / (SAMPLES - 1)).position;
        span = {std::min(span.low, h), std::max(span.high, h)};
    }
    return span;
}

// Velocity and acceleration limits of an extra motion on top of a wave that may use `share` of the
// speed range: half of it goes to the velocity, half to the acceleration.
struct Limits {
    double velocity, acceleration;
};
Limits gentle_limits(const Model& m, double share) {
    double range =
        std::min(m.bottom_max_rpm - m.hover_rpm, m.hover_rpm - m.bottom_min_rpm) / m.hover_rpm;
    const double air = m.throttle_gain * share * range;
    return {m.terminal_velocity * air / 2, GRAVITY * air};
}

// --- Settings ------------------------------------------------------------------------------------

bool has_wave(const Settings& s) {
    return s.mode == "sine" || s.mode == "asymmetric";
}

WaveShape wave_shape(const Settings& s) {
    if (s.mode == "sine")
        return {s.upper_amplitude, s.upper_amplitude, 0.5};
    return {s.upper_amplitude, s.lower_amplitude, s.rise_fall_ratio / (1 + s.rise_fall_ratio)};
}

double number(const Value& value, const char* name) {
    double x;
    if (!to_number(value, x))
        throw Error(std::string(name) + " must be a number");
    return x;
}

}  // namespace

// --- The pieces of a trajectory ------------------------------------------------------------------

SmoothStep SmoothStep::to_rest(double start, double d, Motion from, double target) {
    double gap = target - from.position, v = from.velocity * d, a = from.acceleration * d * d;
    return {start,
            d,
            target,
            {from.position, from.velocity, from.acceleration / 2,
             (20 * gap - 12 * v - 3 * a) / (2 * d * d * d),
             (-30 * gap + 16 * v + 3 * a) / (2 * d * d * d * d),
             (12 * gap - 6 * v - a) / (2 * d * d * d * d * d)}};
}

Motion SmoothStep::at(double t) const {
    double u = t - start;
    if (u >= duration)
        return {target, 0, 0};
    u = std::max(u, 0.0);
    return {c[0] + u * (c[1] + u * (c[2] + u * (c[3] + u * (c[4] + u * c[5])))),
            c[1] + u * (2 * c[2] + u * (3 * c[3] + u * (4 * c[4] + u * 5 * c[5]))),
            2 * c[2] + u * (6 * c[3] + u * (12 * c[4] + u * 20 * c[5]))};
}

PhasePiece::Phase PhasePiece::at(double t) const {
    double dt = std::max(t - start, 0.0), change = f1 - f0;
    if (dt >= ramp)
        return {cycles + f0 * ramp + change * ramp / 2 + f1 * (dt - ramp), f1, 0};
    double u = dt / ramp;
    return {cycles + f0 * dt + change * ramp * (u * u * u - u * u * u * u / 2),
            f0 + change * (3 * u * u - 2 * u * u * u), change * 6 * u * (1 - u) / ramp};
}

WaveShape WavePiece::shape_of(long long cycle) const {
    for (auto s = shapes.rbegin(); s != shapes.rend(); ++s)
        if (cycle >= s->first)
            return s->second;
    return {};  // before the first cycle: flat, so the wave starts from the centre
}

Motion WavePiece::at(double t) const {
    if (kind == REST)
        return {};
    if (kind == STOP)
        return stop.at(t);
    auto [cycles, frequency, frequency_rate] = active_at(phase, t).at(t);
    auto cycle = static_cast<long long>(std::floor(cycles));
    double position = cycles - cycle;  // inside the cycle: 0 at the trough, 1 at the next trough
    WaveShape shape = shape_of(cycle);
    bool rising = position < shape.rise_share;
    double from = rising ? -shape_of(cycle - 1).lower : shape.upper;
    double to = rising ? shape.upper : -shape.lower;
    double share = rising ? shape.rise_share : 1 - shape.rise_share;
    double angle = PI * (rising ? position : position - shape.rise_share) / share;
    double distance = to - from;
    double rate = frequency / share;
    double sine = std::sin(angle);
    double cosine = std::cos(angle);
    return {from + distance * (1 - cosine) / 2, distance * (PI / 2) * sine * rate,
            distance * (PI * PI / 2) * cosine * rate * rate +
                distance * (PI / 2) * sine * frequency_rate / share};
}

// --- Reading the trajectory ----------------------------------------------------------------------

Trajectory::Trajectory(const Config& config, const Model& model)
    : config_(config), model_(model), settings_(config.defaults) {
    centre_ = {{0, 0, settings_.centre, {settings_.centre}}};
    wave_ = {WavePiece{}};
    helpers_ = {{0, settings_.top_assist, settings_.feed_forward}};
    std::string reason = problem(settings_, 0);
    if (!reason.empty())
        throw Error("default settings are not feasible: " + reason);
    if (has_wave(settings_))
        start_wave(wave_shape(settings_), settings_.frequency, 0);
}

Motion Trajectory::sample(double t) {
    sampled_until_ = std::max(sampled_until_, t);
    return planned(t);
}

Motion Trajectory::planned(double t) const {
    Motion a = active_at(centre_, t).at(t), b = active_at(wave_, t).at(t);
    return {a.position + b.position, a.velocity + b.velocity, a.acceleration + b.acceleration};
}

double Trajectory::needed_rpm(double t) const {
    Motion m = planned(t);
    return model_.required_rpm(m.acceleration, m.velocity, m.position);
}

// The feed-forward is read ahead by the blower's lag, so the blower speed arrives on time. Only the
// height is handed out for good: a later change may start inside the part read ahead, and the next
// message then carries the new feed-forward for the same times (the board takes the newest).
TargetPoint Trajectory::point(double t) {
    TargetPoint point;
    point.height = sample(t).position;
    double ahead = t + model_.tau_bottom, needed = needed_rpm(ahead);
    double extra = needed - model_.assist_rpm(assist_level(ahead, needed)) - model_.hover_rpm;
    point.feed_forward = round_half_up(std::clamp(extra, model_.bottom_min_rpm - model_.hover_rpm,
                                                  model_.bottom_max_rpm - model_.hover_rpm));
    if (!active_at(helpers_, t).feed_forward)
        point.feed_forward = 0;
    ahead = t + model_.tau_top;
    point.assist = assist_level(ahead, needed_rpm(ahead));
    return point;
}

// The top blower helps only when the bottom blower alone is not enough.
int Trajectory::assist_level(double t, double rpm) const {
    int setting = active_at(helpers_, t).top_assist;
    double missing = rpm - model_.bottom_max_rpm;
    if (setting <= 0 || missing <= 0)
        return 0;
    int level = 1;
    while (level < 3 && model_.assist_rpm(level) < missing)
        ++level;
    return std::min(round_half_up(level * setting / 1000.0), max_assist_level(setting));
}

double Trajectory::phase(double t) const {
    const WavePiece& wave = active_at(wave_, t);
    return wave.kind == WavePiece::RUN ? active_at(wave.phase, t).at(t).cycles : -1;
}

// --- Changing settings ---------------------------------------------------------------------------

Decision Trajectory::request(double now, const std::string& parameter, const Value& value) {
    Decision decision;
    Settings wanted;
    try {
        wanted = changed(parameter, value, decision.applied);
    } catch (const Error& refusal) {
        return {false, {}, refusal.what()};
    }
    if (!(wanted == settings_)) {
        double from = std::max(now, sampled_until_);
        std::string reason = problem(wanted, from);
        if (!reason.empty())
            return {false, {}, reason};
        apply(wanted, from);
        settings_ = wanted;
    }
    decision.accepted = true;
    return decision;
}

Settings Trajectory::changed(const std::string& parameter, const Value& value,
                             Value& applied) const {
    Settings s = settings_;
    const Config& limits = config_;
    auto amplitude = [&](const char* name) {
        double x = number(value, name), span = limits.usable_max - limits.usable_min;
        if (x < 0)
            throw Error(std::string(name) + " must not be negative");
        if (x > span)
            throw Error(format("%s %g mm is larger than the usable range of %g mm", name, x, span));
        return x;
    };
    if (parameter == "mode") {
        auto mode = std::get_if<std::string>(&value);
        if (!mode ||
            (*mode != "hold" && *mode != "sine" && *mode != "asymmetric" && *mode != "game")) {
            throw Error("unknown mode " + show(value) + "; use hold, sine, asymmetric or game");
        }
        applied = s.mode = *mode;
    } else if (parameter == "centre") {
        applied = s.centre = number(value, "centre");
    } else if (parameter == "upper_amplitude") {
        applied = s.upper_amplitude = amplitude("upper amplitude");
    } else if (parameter == "lower_amplitude") {
        applied = s.lower_amplitude = amplitude("lower amplitude");
    } else if (parameter == "frequency") {
        double x = number(value, "frequency");
        if (x < limits.frequency_min || x > limits.frequency_max) {
            throw Error(format("frequency %g Hz is outside the offered range %g to %g Hz", x,
                               limits.frequency_min, limits.frequency_max));
        }
        applied = s.frequency = x;
    } else if (parameter == "rise_fall_ratio") {
        double x = number(value, "rise-to-fall ratio");
        if (x < limits.ratio_min || x > limits.ratio_max) {
            throw Error(format("rise-to-fall ratio %g is outside the range %g to %g", x,
                               limits.ratio_min, limits.ratio_max));
        }
        applied = s.rise_fall_ratio = x;
    } else if (parameter == "top_assist") {
        double x = number(value, "top-blower assist");
        if (x < 0 || x > 1000)
            throw Error(format("top-blower assist %g is outside the range 0 to 1000", x));
        s.top_assist = round_half_up(x);
        applied = static_cast<long long>(s.top_assist);
    } else if (parameter == "feed_forward") {
        s.feed_forward = number(value, "feed-forward") >= 0.5;
        applied = static_cast<long long>(s.feed_forward);
    } else {
        throw Error("unknown parameter '" + parameter + "'");
    }
    return s;
}

Value Trajectory::value_of(const std::string& parameter) const {
    const Settings& s = settings_;
    const std::map<std::string, Value> values{
        {"mode", s.mode},
        {"centre", s.centre},
        {"upper_amplitude", s.upper_amplitude},
        {"lower_amplitude", s.lower_amplitude},
        {"frequency", s.frequency},
        {"rise_fall_ratio", s.rise_fall_ratio},
        {"top_assist", static_cast<long long>(s.top_assist)},
        {"feed_forward", static_cast<long long>(s.feed_forward)}};
    auto found = values.find(parameter);
    return found == values.end() ? Value() : found->second;
}

std::string Trajectory::problem(const Settings& wanted, double from) const {
    const double lowest = config_.usable_min, highest = config_.usable_max;
    if (wanted.centre < lowest || wanted.centre > highest) {
        return format("centre %g mm is outside the usable range %g to %g mm", wanted.centre, lowest,
                      highest);
    }
    if (!has_wave(wanted))
        return "";

    // Every shape that is flown from now on: the running one, the planned ones and the wanted one.
    std::vector<WaveShape> shapes;
    double frequency = wanted.frequency;
    const WavePiece& wave = wave_.back();
    if (wave.kind == WavePiece::RUN && wave.start <= from) {
        auto now = active_at(wave.phase, from).at(from);
        frequency = std::max(frequency, now.frequency);
        auto cycle = static_cast<long long>(std::floor(now.cycles));
        shapes.push_back(wave.shape_of(cycle));
        for (auto& [first, shape] : wave.shapes)
            if (first > cycle)
                shapes.push_back(shape);
    }
    if (shapes.empty() || shapes.back() != wave_shape(wanted))
        shapes.push_back(wave_shape(wanted));

    const Span centre_now = span_from(active_at(centre_, from), from);
    const double centre_next = centre_.back().target;
    double centre_low = std::min({centre_now.low, centre_next, wanted.centre});
    double centre_high = std::max({centre_now.high, centre_next, wanted.centre});
    Window window = speed_window(model_, config_.steady_share, wanted.top_assist);

    for (size_t i = 0; i < shapes.size(); ++i) {
        const WaveShape& s = shapes[i];
        double peak = centre_high + s.upper;
        double trough = centre_low - s.lower;
        double height = s.upper + s.lower;
        if (peak > highest + SPAN_ACCURACY) {
            return format(
                "peak %g mm (centre %g mm + upper amplitude %g mm) is above the usable maximum %g "
                "mm",
                peak, centre_high, s.upper, highest);
        }
        if (trough < lowest - SPAN_ACCURACY) {
            return format(
                "trough %g mm (centre %g mm - lower amplitude %g mm) is below the usable minimum "
                "%g mm",
                trough, centre_low, s.lower, lowest);
        }
        struct Move {
            const char* name;
            double distance, rate;
        };
        std::vector<Move> moves{{"the rise", height, frequency / s.rise_share},
                                {"the fall", -height, frequency / (1 - s.rise_share)}};
        if (i > 0 && shapes[i - 1].lower + s.upper > height) {
            moves.push_back({"the first rise after the change", shapes[i - 1].lower + s.upper,
                             frequency / s.rise_share});
        }
        for (const Move& move : moves) {
            const double speed = PI / 2 * std::fabs(move.distance) * move.rate;
            const double most = config_.wave_speed_max;
            if (most > 0 && speed > most) {
                return format(
                    "%s at %g Hz moves at up to %.0f mm/s, and the rig follows at most %g mm/s; "
                    "this shape can be flown up to %.2f Hz",
                    move.name, frequency, speed, most,
                    std::floor(100 * frequency * most / speed) / 100);
            }
            std::string reason =
                cannot_follow(model_, window, half_cosine(move.distance, move.rate));
            if (!reason.empty())
                return format("%s at %g Hz ", move.name, frequency) + reason;
        }
    }
    return "";
}

void Trajectory::apply(const Settings& wanted, double from) {
    events_.push_back(from);
    WavePiece& wave = wave_.back();
    const bool running = wave.kind == WavePiece::RUN, started = running && wave.start <= from;

    if (running && wanted.frequency != settings_.frequency) {
        if (started) {
            auto now = active_at(wave.phase, from).at(from);
            double ramp =
                frequency_ramp(wave, now.cycles, std::fabs(wanted.frequency - now.frequency));
            wave.phase.push_back({from, now.cycles, now.frequency, wanted.frequency, ramp});
            events_.push_back(from + ramp);
        } else {
            wave.phase = {{wave.start, 0, wanted.frequency, wanted.frequency, 0}};
        }
    }

    const bool had = has_wave(settings_), wants = has_wave(wanted);
    if (had != wants || (wants && wave_shape(wanted) != wave_shape(settings_))) {
        if (!running) {
            start_wave(wave_shape(wanted), wanted.frequency, from);
        } else if (!wants) {
            if (started)
                stop_wave(from);
            else
                wave_.pop_back();
        } else if (started) {  // the new shape begins at the next trough
            auto next = static_cast<long long>(
                std::ceil(active_at(wave.phase, from).at(from).cycles - 1e-9));
            while (!wave.shapes.empty() && wave.shapes.back().first >= next)
                wave.shapes.pop_back();
            wave.shapes.push_back({next, wave_shape(wanted)});
        } else {
            wave.shapes = {{0, wave_shape(wanted)}};
        }
    }

    if (wanted.centre != settings_.centre)
        move_centre(wanted.centre, from);
    if (wanted.top_assist != settings_.top_assist || wanted.feed_forward != settings_.feed_forward)
        helpers_.push_back({from, wanted.top_assist, wanted.feed_forward});
}

void Trajectory::start_wave(const WaveShape& shape, double frequency, double from) {
    const WavePiece& last = wave_.back();
    double free_from = last.kind == WavePiece::STOP ? last.stop.end() : last.start;
    WavePiece run;
    run.kind = WavePiece::RUN;
    run.start = std::max({from, free_from, centre_busy_until_});
    run.phase = {{run.start, 0, frequency, frequency, 0}};
    run.shapes = {{0, shape}};
    events_.push_back(run.start);
    wave_.push_back(std::move(run));
}

void Trajectory::stop_wave(double from) {
    const WavePiece& wave = wave_.back();
    const Window window = speed_window(model_, 1 - config_.centre_step_share);
    WavePiece piece;
    piece.kind = WavePiece::STOP;
    // Where the wave moves too fast to stop, a longer stop only swings further out. The wave itself
    // is a motion the ball can follow, so it runs on to the first moment from which a stop fits and
    // stays between the heights the wave visits; at a peak or trough, where it stands, one does.
    for (piece.start = from;; piece.start += STOP_SEARCH_S) {
        const Motion now = wave.at(piece.start);
        const auto cycle = static_cast<long long>(
            std::floor(active_at(wave.phase, piece.start).at(piece.start).cycles));
        const WaveShape before = wave.shape_of(cycle - 1), shape = wave.shape_of(cycle);
        const double low = -std::max(before.lower, shape.lower), high = shape.upper;
        for (double d = config_.wave_stop_min_s; d <= LONGEST_STOP_S; d *= STRETCH) {
            piece.stop = SmoothStep::to_rest(piece.start, d, now, 0);
            const Span span = span_from(piece.stop, piece.start);
            if (span.low >= low - SPAN_ACCURACY && span.high <= high + SPAN_ACCURACY &&
                cannot_follow(model_, window, samples_of(piece.stop)).empty()) {
                events_.push_back(piece.stop.end());
                wave_.push_back(std::move(piece));
                return;
            }
        }
    }
}

// Duration of a frequency change, long enough to keep its extra acceleration small.
double Trajectory::frequency_ramp(const WavePiece& wave, double cycles, double change) const {
    auto cycle = static_cast<long long>(std::floor(cycles));
    double worst = 0;
    WaveShape before = wave.shape_of(cycle - 1);
    auto look_at = [&](const WaveShape& shape) {
        double height = std::max(shape.upper + shape.lower, before.lower + shape.upper);
        worst = std::max(worst, height / std::min(shape.rise_share, 1 - shape.rise_share));
        before = shape;
    };
    look_at(wave.shape_of(cycle));
    for (auto& [first, shape] : wave.shapes)
        if (first > cycle)
            look_at(shape);
    double limit = gentle_limits(model_, config_.frequency_ramp_share).acceleration;
    return std::max(config_.frequency_ramp_min_s, RAMP_SLOPE * change * worst * (PI / 2) / limit);
}

Trajectory::CentreStep Trajectory::centre_step(double target, double from) const {
    Motion now = active_at(centre_, from).at(from);
    const WavePiece& wave = wave_.back();
    const bool wave_busy =
        wave.kind == WavePiece::RUN || (wave.kind == WavePiece::STOP && wave.stop.end() > from);
    const Limits limits = gentle_limits(model_, config_.centre_step_share);
    const bool gentle = wave_busy && std::fabs(now.velocity) <= limits.velocity &&
                        std::fabs(now.acceleration) <= limits.acceleration;
    const Window window = speed_window(model_, config_.steady_share);
    auto fits = [&](const SmoothStep& step) {
        Curve curve = samples_of(step);
        if (!gentle)
            return cannot_follow(model_, window, curve).empty();
        return std::all_of(curve.begin(), curve.end(), [&](const Motion& p) {
            return std::fabs(p.velocity) <= limits.velocity * 1.0001 &&
                   std::fabs(p.acceleration) <= limits.acceleration * 1.0001;
        });
    };
    // Still on the way to an earlier height: someone drags the centre, so a shorter step keeps up.
    const bool dragged = active_at(centre_, from).end() > from;
    double distance = std::fabs(target - now.position);
    double duration = dragged ? config_.follow_step_min_s : config_.centre_step_min_s;
    if (gentle) {
        duration = std::max({duration, STEP_VELOCITY * distance / limits.velocity,
                             std::sqrt(STEP_ACCELERATION * distance / limits.acceleration)});
    }
    // A step that starts fast swings past its target, and the ball may be able to follow it far out
    // of the tube. So a new step stays between the heights the present one still visits and the new
    // target: by that, the centre never leaves the heights that were asked for.
    const SmoothStep& current = active_at(centre_, from);
    Span allowed = span_from(current, from);
    allowed = {std::min(allowed.low, target), std::max(allowed.high, target)};
    auto stays = [&](const SmoothStep& step) {
        const Span span = span_from(step, step.start);
        return span.low >= allowed.low - SPAN_ACCURACY && span.high <= allowed.high + SPAN_ACCURACY;
    };
    // One way always works: the present step fits and ends at rest, and from rest a long enough
    // step fits. The other is to turn at once; it may be impossible while the target moves fast (a
    // finger whipping the slider sent it kilometres out of the tube in the first test with M3's
    // board). The way that arrives first is taken.
    const double rest = std::max(from, current.end());
    double d = duration;
    SmoothStep later = SmoothStep::to_rest(rest, d, current.at(rest), target);
    while (!fits(later))
        later = SmoothStep::to_rest(rest, d *= STRETCH, current.at(rest), target);
    for (d = duration; from + d <= later.end(); d *= STRETCH) {
        const SmoothStep turn = SmoothStep::to_rest(from, d, now, target);
        if (stays(turn) && fits(turn))
            return {turn, gentle, false};
    }
    return {later, gentle, rest > from};
}

void Trajectory::move_centre(double target, double from) {
    const auto [step, gentle, waited] = centre_step(target, from);
    centre_waited_ = waited;
    while (centre_.size() > 1 && centre_.back().start > step.start)  // a waiting step is replaced
        centre_.pop_back();
    centre_.push_back(step);
    events_.push_back(step.end());
    if (gentle)
        return;
    centre_busy_until_ = step.end();
    WavePiece& wave = wave_.back();
    if (wave.kind == WavePiece::RUN && wave.start > from) {  // a planned wave waits for the step
        wave.start = wave.phase[0].start = std::max(wave.start, step.end());
        events_.push_back(wave.start);
    }
}

void Trajectory::forget_before(double t) {
    auto trim = [t](auto& items) {  // keeps the item active at t and everything after it
        while (items.size() > 1 && items[1].start <= t)
            items.erase(items.begin());
    };
    trim(centre_);
    trim(wave_);
    trim(helpers_);
    events_.erase(std::remove_if(events_.begin(), events_.end(), [t](double e) { return e < t; }),
                  events_.end());
    WavePiece& wave = wave_.front();
    if (wave.kind != WavePiece::RUN || wave.start > t)
        return;
    trim(wave.phase);
    long long keep = static_cast<long long>(std::floor(wave.phase.front().at(t).cycles)) - 1;
    while (wave.shapes.size() > 1 && wave.shapes[1].first <= keep)
        wave.shapes.erase(wave.shapes.begin());
}

}  // namespace m4
