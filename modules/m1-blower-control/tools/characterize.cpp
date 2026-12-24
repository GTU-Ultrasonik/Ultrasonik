#include "characterize.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include "cli.hpp"

namespace fs = std::filesystem;

namespace m1 {

namespace {

// Blower plan. The real blower needs about 10 s from rest to full speed and 2 to 4 s for a 10 % step in power
// (measured on 23 December 2026), so every level is held until the speed is steady.
constexpr double CURVE_LEVEL_S = 6.0;
constexpr double SWEEP_LEVEL_S = 5.0;
constexpr double SPINUP_S = 12.0;
constexpr double STEP_PRE_S = 8.0;         // also from rest
constexpr double STEP_S = 8.0;
constexpr int STEADY_MS = 1000;            // the last part of a level, used for its mean speed
constexpr double STANDSTILL_MAX_S = 20.0;  // a stop waits at most this long for 0 rpm

// Ball plan: every leg ends early when the ball has moved far enough, so it never leaves the tube.
constexpr double BALL_TRAVEL_MM = 100;    // each leg moves the ball about this far
constexpr double BALL_LEG_MAX_S = 3.0;
constexpr double HOLD_KP = 1.0;           // the slow height loop that finds the hover speed: rpm per mm
constexpr double HOLD_KI = 0.3;           // rpm per mm-second
constexpr int HOLD_SETTLE_SAMPLES = 200;  // ball within HOLD_BAND_MM for 2 s -> hover speed
constexpr double HOLD_BAND_MM = 15;
constexpr double HOLD_MAX_S = 25.0;
constexpr double HOLD_LIFT_RPM_S = 300.0;  // while the ball still rests on the grille the speed rises this fast
constexpr double HOLD_GRILLE_MM = 60;      // below this the ball counts as resting on the grille
constexpr double ASSIST_START_MM = BALL_CENTRE_MM - 100;
constexpr double ASSIST_SINK = 0.02;       // bottom blower 2 % below hover: the ball sinks slowly
constexpr double ASSIST_RISE_MM = 140;
constexpr double ASSIST_RISE_MAX_S = 1.6;

std::string text(double value, int decimals) {
    char out[48];
    std::snprintf(out, sizeof out, "%.*f", decimals, value);
    return out;
}
std::string text(int value) { return std::to_string(value); }
std::string text(const Height& height) { return height ? text(*height, 1) : ""; }

// Time after which the speed stays within 2 % of the target.
template <class Samples>
int settle_ms(const Samples& samples, double target, int t0) {
    int last_outside = 0;
    for (const auto& s : samples)
        if (std::fabs(s.rpm - target) > 0.02 * target)
            last_outside = s.t_ms - t0;
    return last_outside;
}

}  // namespace

// --- M2's heights --------------------------------------------------------------------------------

Height height_of_message(const std::string& json) {
    const Meta message = json_members(json);
    if (member(message, "type") != "\"height\"" || member(message, "filt_valid") != "true")
        return {};
    const std::string value = member(message, "filt_mm");
    char* end = nullptr;
    const double mm = std::strtod(value.c_str(), &end);
    if (value.empty() || *end || !std::isfinite(mm))
        return {};
    return std::round(mm * 10) / 10;
}

struct UdpHeights::State {
#ifdef _WIN32
    SOCKET socket = INVALID_SOCKET;
#else
    int socket = -1;
#endif
    std::atomic<bool> stop{false};
    std::mutex mutex;
    Height height;
    std::chrono::steady_clock::time_point at;
    std::thread thread;

    void close_socket() {
#ifdef _WIN32
        closesocket(socket);
        WSACleanup();
#else
        close(socket);
#endif
    }
};

UdpHeights::UdpHeights(int port) : state_(std::make_unique<State>()) {
    State* s = state_.get();
#ifdef _WIN32
    WSADATA data;
    WSAStartup(MAKEWORD(2, 2), &data);
    const DWORD timeout = 200;
#else
    const timeval timeout = {0, 200000};
#endif
    s->socket = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(static_cast<uint16_t>(port));
    setsockopt(s->socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof timeout);
    if (bind(s->socket, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) {
        s->close_socket();
        throw std::runtime_error("cannot listen on UDP port " + std::to_string(port) + " (is it in use?)");
    }
    s->thread = std::thread([s] {
        char buffer[4096];
        while (!s->stop) {
            const auto n = recv(s->socket, buffer, sizeof buffer, 0);
            if (n <= 0)
                continue;
            if (const Height height = height_of_message(std::string(buffer, static_cast<size_t>(n)))) {
                std::lock_guard<std::mutex> lock(s->mutex);
                s->height = height;
                s->at = std::chrono::steady_clock::now();
            }
        }
    });
}

UdpHeights::~UdpHeights() {
    state_->stop = true;
    state_->thread.join();
    state_->close_socket();
}

Height UdpHeights::now(const FanState&) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (std::chrono::steady_clock::now() - state_->at >= std::chrono::milliseconds(200))
        return {};
    return state_->height;
}

// --- running and recording -----------------------------------------------------------------------

std::vector<int> sweep_speeds() {
    std::vector<int> out;
    for (int i = 0; i < 8; ++i)
        out.push_back(800 + i * (RPM_MAX - 800) / 7);
    return out;
}

Characterizer::Characterizer(Link& link, HeightSource* heights, Log log, int first_run, bool top_blower)
    : m3_(link), heights_(heights), log_(std::move(log)), top_blower_(top_blower), run_(first_run - 1) {
    m3_.on_sample = [this](const Command&, const FanState& s) {
        // every fan_state, also while stopping or bringing the ball back
        height_ = with_ball_ && heights_ ? heights_->now(s) : Height{};
    };
}

void Characterizer::ensure_armed() {
    const int state = m3_.last().state;
    if (m3_.have_state() && (state == M1_ARMED || state == M1_RUN))
        return;
    if (!m3_.rearm()) {
        throw std::runtime_error("the blower controller does not arm (state " +
                                 std::string(m3_.have_state() ? state_name(m3_.last().state) : "unknown") + ")");
    }
}

// Bottom blower off, armed, for at least `seconds` and until it stands still.
void Characterizer::stop(double seconds) {
    ensure_armed();
    m3_.hold(0, seconds);
    for (int i = cycles(STANDSTILL_MAX_S); i > 0 && m3_.last().rpm > 0; --i)
        m3_.send(0);
}

void Characterizer::new_run(const std::string& test) {
    ++run_;
    test_ = test;
    run_start_ms_.reset();
}

void Characterizer::record(int rep, const std::string& name, int command, int top, bool bench, const FanState& s) {
    const int t = static_cast<int>(std::lround(s.t_s * 1000));
    if (!run_start_ms_)
        run_start_ms_ = t;
    const std::string h = text(height_);
    add("step_traces.csv", {text(rep), name, text(t), text(command), text(s.rpm), text(s.bottom_pm),
                            text(s.top_pm), text(s.state), h});
    data_.samples.push_back({text(t - *run_start_ms_), test_, text(run_), bench ? "" : text(command), text(top),
                             bench ? text(command) : "", text(s.rpm), text(s.bottom_pm), text(s.top_pm),
                             text(s.state), h, h.empty() ? "0" : "1"});
    if (s.state != M1_RUN && s.state != M1_ARMED) {
        throw std::runtime_error("the controller switched off during " + name + " (state " + state_name(s.state) +
                                 ", " + fault_name(s.fault) + ")");
    }
}

// Holds a command for `seconds`, or until the height satisfies `until`, and records every fan_state.
std::vector<Characterizer::Sample> Characterizer::trace(int rep, const std::string& name, int command,
                                                        double seconds, int top, bool bench, const Until& until) {
    std::vector<Sample> out;
    const uint8_t flags = bench ? CT_FCMD_ENABLE | CT_FCMD_BENCH : CT_FCMD_ENABLE;
    bool reached = false;
    for (int i = cycles(seconds); i > 0 && !reached; --i) {
        for (const FanState& s : m3_.send(command, top, flags)) {
            record(rep, name, command, top, bench, s);
            out.push_back({static_cast<int>(std::lround(s.t_s * 1000)), s.rpm, s.top_pm, height_});
            reached = reached || (until && height_ && until(*height_));
        }
    }
    if (out.empty())
        throw std::runtime_error("no fan_state during " + name);
    return out;
}

// --- blower plan ---------------------------------------------------------------------------------

void Characterizer::speed_curve(int rep) {
    stop();
    new_run("speed_curve");
    Table rows;
    // From high to low: a blower that already turns keeps turning at a power that may not start it.
    for (auto level = CURVE_POWERS.rbegin(); level != CURVE_POWERS.rend(); ++level) {
        const int pm = *level;
        ensure_armed();
        const auto samples = trace(rep, "curve_" + text(pm), pm, CURVE_LEVEL_S, 0, true);
        double sum = 0, squares = 0;
        int n = 0;
        for (const Sample& s : samples) {
            if (s.t_ms >= samples.back().t_ms - STEADY_MS) {
                sum += s.rpm;
                ++n;
            }
        }
        const double mean = sum / n;
        for (const Sample& s : samples)
            if (s.t_ms >= samples.back().t_ms - STEADY_MS)
                squares += (s.rpm - mean) * (s.rpm - mean);
        rows.insert(rows.begin(), {text(rep), text(pm), text(mean, 1), text(std::sqrt(squares / n), 1), text(n)});
    }
    for (Row& row : rows)
        add("speed_curve.csv", std::move(row));
}

// M4's speed_sweep: the wanted speed steps through the whole range (closed loop).
void Characterizer::speed_sweep(int rep) {
    stop();
    new_run("speed_sweep");
    for (int rpm : sweep_speeds())
        trace(rep, "sweep_" + text(rpm), rpm, SWEEP_LEVEL_S);
}

void Characterizer::spin_up(int rep) {
    for (int percent : SPINUP_PERCENT) {
        stop(3.0);  // from standstill
        const int target = RPM_MAX * percent / 100;
        new_run("spin_up");
        const auto samples = trace(rep, "spinup_" + text(percent), target, SPINUP_S);
        const int t0 = samples.front().t_ms - 10;
        std::string first, t90;
        for (const Sample& s : samples) {
            if (first.empty() && s.rpm > 0)
                first = text(s.t_ms - t0);
            if (t90.empty() && s.rpm >= 0.9 * target)
                t90 = text(s.t_ms - t0);
        }
        add("spinup.csv", {text(rep), text(percent), text(target), first, t90,
                           t90.empty() ? "" : text(settle_ms(samples, target, t0)),
                           t90.empty() ? "90 % not reached (blower too weak for this speed)" : "none"});
    }
}

void Characterizer::speed_steps(int rep) {
    for (const auto& [from, to] : STEPS) {
        const int r0 = RPM_MAX * from / 100, r1 = RPM_MAX * to / 100;
        const std::string name = "step_" + text(from) + "_" + text(to);
        ensure_armed();
        new_run("speed_step");  // one run: the speed before and after
        trace(rep, name + "_pre", r0, STEP_PRE_S);
        const auto samples = trace(rep, name, r1, STEP_S);
        const int t0 = samples.front().t_ms - 10;
        double overshoot = 0, error = 0;
        int n = 0;
        for (const Sample& s : samples) {
            overshoot = std::max<double>(overshoot, r1 > r0 ? s.rpm - r1 : r1 - s.rpm);
            if (s.t_ms >= samples.back().t_ms - STEADY_MS) {
                error += std::abs(s.rpm - r1);
                ++n;
            }
        }
        add("steps.csv", {text(rep), text(r0), text(r1), text(overshoot / std::abs(r1 - r0) * 100, 2),
                          text(settle_ms(samples, r1, t0)), text(error / std::max(n, 1) / r1 * 100, 2)});
    }
}

void Characterizer::top_levels(int rep) {
    ensure_armed();
    new_run("top_levels");
    trace(rep, "top_pre", RPM_MAX / 2, STEP_PRE_S);
    for (int level = 0; level < TOP_LEVELS; ++level) {
        const Sample last = trace(rep, "top_" + text(level), RPM_MAX / 2, 1.0, level).back();
        add("top_levels.csv", {text(rep), text(level), text(last.top_pm), text(last.rpm), text(last.height)});
    }
}

// --- ball plan -----------------------------------------------------------------------------------

// Holds the ball at `target` with a slow PI loop on the height and returns the hover speed: the mean measured speed
// while the ball stayed within HOLD_BAND_MM for 2 s. A slow loop on purpose: it only has to find the speed that
// holds the ball, not to follow anything (M3 does the real control).
// The run is recorded from the moment the ball has left the grille: a ball resting on the grille does not follow the
// free-flight model M4 fits, and such samples spoil the fit.
std::optional<double> Characterizer::hold_height(int rep, double target, double start_rpm, bool recorded) {
    double integral = start_rpm;
    int rpm = static_cast<int>(integral);
    std::vector<int> settled;  // measured speeds since the ball is in the band
    bool started = false;
    for (int i = cycles(HOLD_MAX_S); i > 0; --i) {
        bool in_band = false;
        if (height_) {
            const double error = target - *height_;
            integral += *height_ < HOLD_GRILLE_MM ? HOLD_LIFT_RPM_S * 0.01 : HOLD_KI * error * 0.01;
            integral = std::clamp(integral, 800.0, RPM_MAX * 0.9);
            rpm = static_cast<int>(std::clamp(integral + HOLD_KP * error, 800.0, RPM_MAX * 0.9));
            in_band = std::fabs(error) < HOLD_BAND_MM;
            if (!in_band)
                settled.clear();
        }
        for (const FanState& s : m3_.send(rpm)) {
            if (s.state != M1_RUN && s.state != M1_ARMED)
                throw std::runtime_error(std::string("the controller switched off while holding the ball (") +
                                         fault_name(s.fault) + ")");
            if (recorded && !started && height_ && *height_ >= HOLD_GRILLE_MM) {
                new_run("hover");
                started = true;
            }
            if (started)
                record(rep, "hover", rpm, 0, false, s);
            if (in_band)
                settled.push_back(s.rpm);
        }
        if (settled.size() >= static_cast<size_t>(HOLD_SETTLE_SAMPLES)) {
            double sum = 0;
            for (size_t k = settled.size() - HOLD_SETTLE_SAMPLES; k < settled.size(); ++k)
                sum += settled[k];
            return sum / HOLD_SETTLE_SAMPLES;
        }
    }
    return {};
}

// Hover speed at each height: from the ball resting on the grille the slow height loop lifts it to the height and
// holds it there. Returns the hover speed at the centre.
std::optional<double> Characterizer::hover(int rep) {
    std::optional<double> lowest, centre;
    for (int mm : HOVER_MM) {
        stop(3.0);
        const auto rpm = hold_height(rep, mm, lowest ? 0.9 * *lowest : 1500.0, true);
        if (!rpm) {
            log_("hover " + text(mm) + " mm: the ball did not settle within " + text(HOLD_MAX_S, 0) + " s");
            continue;
        }
        const Table& traces = data_.summaries["step_traces.csv"];
        int low = RPM_MAX * 2, high = 0;
        for (size_t k = traces.size() - HOLD_SETTLE_SAMPLES; k < traces.size(); ++k) {
            const int speed = std::atoi(traces[k][4].c_str());
            low = std::min(low, speed), high = std::max(high, speed);
        }
        add("hover.csv", {text(rep), text(mm), text(*rpm, 1), text((high - low) / *rpm * 100, 2)});
        if (!lowest)
            lowest = rpm;
        if (mm == BALL_CENTRE_MM)
            centre = rpm;
    }
    return centre;
}

// M4's ball_step: the ball floats, then the blower runs a little faster and a little slower than the hover speed, so
// the ball rises and falls about BALL_TRAVEL_MM around the centre.
void Characterizer::ball_step(int rep, double hover_rpm) {
    for (double size : BALL_STEP_SIZES) {
        const std::string name = "ball_step_" + text(size, 2);
        if (!hold_height(rep, BALL_CENTRE_MM, hover_rpm, false)) {
            log_(name + ": the ball is not near the centre, skipped");
            continue;
        }
        const int level = static_cast<int>(hover_rpm), up = static_cast<int>(hover_rpm * (1 + size)),
                  down = static_cast<int>(hover_rpm * (1 - size));
        const auto above = [](double limit) { return [limit](double h) { return h >= limit; }; };
        const auto below = [](double limit) { return [limit](double h) { return h <= limit; }; };
        new_run("ball_step");
        trace(rep, name, level, 0.6);
        trace(rep, name, up, BALL_LEG_MAX_S, 0, false, above(BALL_CENTRE_MM + BALL_TRAVEL_MM));
        trace(rep, name, down, 2 * BALL_LEG_MAX_S, 0, false, below(BALL_CENTRE_MM - BALL_TRAVEL_MM));
        trace(rep, name, up, BALL_LEG_MAX_S, 0, false, above(BALL_CENTRE_MM));
        trace(rep, name, level, 0.4);
    }
}

// M4's top_assist: the bottom blower slightly below hover (the ball sinks slowly), then the top blower at each assist
// level until the ball has risen ASSIST_RISE_MM.
void Characterizer::top_assist(int rep, double hover_rpm) {
    const int bottom = static_cast<int>(hover_rpm * (1 - ASSIST_SINK));
    for (int level = 1; level < TOP_LEVELS; ++level) {
        const std::string name = "top_assist_" + text(level);
        if (!hold_height(rep, ASSIST_START_MM, hover_rpm, false)) {
            log_(name + ": the ball is not near its start height, skipped");
            continue;
        }
        new_run("top_assist");
        trace(rep, name, bottom, 1.0);
        trace(rep, name, bottom, ASSIST_RISE_MAX_S, level, false,
              [](double h) { return h >= ASSIST_START_MM + ASSIST_RISE_MM; });
        trace(rep, name, bottom, 1.0);
    }
}

// --- plans ---------------------------------------------------------------------------------------

void Characterizer::run_blower() {
    with_ball_ = false;
    for (int rep = 1; rep <= REPEATS; ++rep) {
        log_("repetition " + text(rep) + "/" + text(REPEATS) + ": blower plan");
        speed_curve(rep);
        speed_sweep(rep);
        spin_up(rep);
        speed_steps(rep);
        if (top_blower_)
            top_levels(rep);
    }
    stop();
}

void Characterizer::run_ball() {
    with_ball_ = true;
    for (int rep = 1; rep <= REPEATS; ++rep) {
        log_("repetition " + text(rep) + "/" + text(REPEATS) + ": ball plan");
        const auto centre = hover(rep);
        if (!centre) {
            log_("repetition " + text(rep) + ": no hover speed at the centre, ball tests skipped");
            continue;
        }
        ball_step(rep, *centre);
        if (top_blower_)
            top_assist(rep, *centre);
    }
    stop(3.0);
}

// --- the command ---------------------------------------------------------------------------------

int characterize_command(const std::vector<std::string>& args) {
    const Options options(args, {"--port", "--baud", "--heights", "--plan", "--gain", "--out", "--validate"},
                          {"--no-plots", "--no-top"});
    if (options.has("--validate")) {
        const fs::path folder = options.get("--validate");
        const auto errors = validate(folder);
        for (const std::string& e : errors)
            std::printf("%s\n", e.c_str());
        if (errors.empty())
            std::printf("%s: valid (%s)\n", folder.string().c_str(), FORMAT_VERSION.c_str());
        return errors.empty() ? 0 : 1;
    }
    const bool real = options.has("--port");
    const std::string plan = options.get("--plan", options.has("--heights") ? "all" : "blower");
    if (plan != "blower" && plan != "ball" && plan != "all")
        throw UsageError("--plan is blower, ball or all");
    if (plan != "blower" && !options.has("--heights"))
        throw UsageError("the ball plan needs M2's heights: --heights <udp port>");
    const bool append = plan == "ball";
    if (append && !(options.has("--out") && fs::exists(fs::path(options.get("--out")) / CONTRACT_FILE)))
        throw UsageError("the ball plan adds to the folder of the blower plan: --out <that folder>");

    const double gain = options.number("--gain", 1.0);
    const std::string stamp = time_stamp();
    const fs::path out = options.get("--out", (generated_folder() / ("dataset_" + stamp)).string());
    std::unique_ptr<HeightSource> heights;
    if (options.has("--heights"))
        heights = std::make_unique<UdpHeights>(options.integer("--heights", 0));
    const std::unique_ptr<Link> link = open_link(options, gain, false);

    const auto start = std::chrono::steady_clock::now();
    Characterizer run(*link, heights.get(), [](const std::string& line) {
        std::printf("%s\n", line.c_str());
        std::fflush(stdout);
    }, append ? last_run(out) + 1 : 1, !options.has("--no-top"));
    if (plan != "ball")
        run.run_blower();
    if (plan != "blower")
        run.run_ball();
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    const Meta meta = {
        {"format", json_text(FORMAT_VERSION)},
        {"created", json_text(stamp)},
        {"link", json_text(real ? "serial " + options.get("--port") : "virtual board")},
        {"blower", json_text(real ? "real" : "simulated (gain " + text(gain, 2) + ")")},
        {"repeats", text(REPEATS)},
        {"plans", plan == "all" ? "[\"ball\", \"blower\"]" : "[" + json_text(plan) + "]"},
        {"top_blower", options.has("--no-top") ? "false" : "true"},
        {"hover", json_text(plan == "blower" ? "not measured (needs the rig and M2, R1.12)" : "measured")},
        {"contract_file", json_text(CONTRACT_FILE)},
        {"system", json_text(system_name())},
        {"rpm_max", text(RPM_MAX)},
        {"power_max_pm", text(POWER_MAX_PM)},
        {"pulses_per_rev", text(static_cast<int>(M1_PULSES_PER_REV))},
        {"run_s_" + plan, text(seconds, 1)},
    };
    write_dataset(out, run.data(), meta, append);
    const auto errors = validate(out);
    std::string plots;
    if (!options.has("--no-plots"))
        for (const std::string& name : write_plots(out))
            plots += " " + name;
    std::printf("dataset %s (%.1f s, plan %s): %s; plots:%s\n", out.string().c_str(), seconds, plan.c_str(),
                errors.empty() ? "valid" : "INVALID", plots.empty() ? " none" : plots.c_str());
    for (const std::string& e : errors)
        std::printf("   %s\n", e.c_str());
    return errors.empty() ? 0 : 1;
}

}  // namespace m1
