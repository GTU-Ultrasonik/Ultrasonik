// Every M4 test. Writes reports/test_report.md with the measured value of each requirement.
//
//   M4_LONG=1            the durations of the documentation (10 min of targets) instead of 20 s
//   M4_RIG_DATASET=FILE  also checks R4.6 on the dataset measured on the rig
#include <random>
#include <optional>
#include <functional>
#include <numeric>
#include <sstream>
#include <thread>

#include "board.hpp"
#include "rig_log.hpp"
#include "hand.hpp"
#include "remote.hpp"
#include "rig.hpp"
#include "shading.hpp"
#include "simulation.hpp"
#include "tcp_server.hpp"
#include "uc_files.h"
#include "uc_msg.h"
#include "uc_test.h"

using namespace m4;

namespace {

const double PI = std::acos(-1.0);
const fs::path TEMP = fs::temp_directory_path() / "m4_tests";
// The shipped settings with the limits of the simulated rig, and the start values the Python
// reference was recorded with.
const Config CONFIG = [] {
    Config c = stand_in_limits(load_config());
    c.defaults.upper_amplitude = c.defaults.lower_amplitude = 100;
    c.defaults.frequency = 0.1;
    c.defaults.rise_fall_ratio = 1;
    return c;
}();
const bool LONG = std::getenv("M4_LONG") != nullptr;
// A simulated rig with the brushless motor: about the numbers that the flights of 30 December gave.
const Model RIG_LIKE = [] {
    Model m;
    m.hover_rpm = 2004;
    m.terminal_velocity = 6250;
    m.tau_bottom = 0.145;
    m.throttle_gain = 0.43;
    m.moving_loss = 0.07;
    m.bottom_min_rpm = 1120;
    m.bottom_max_rpm = 3200;
    return m;
}();

Value text(const char* s) {
    return std::string(s);
}
bool contains(const std::string& s, const std::string& part) {
    return s.find(part) != std::string::npos;
}

template <class Action>
std::string error_of(Action action) {  // the message of the Error that action throws, "" when none
    try {
        action();
    } catch (const Error& error) {
        return error.what();
    }
    return "";
}

// --- Report --------------------------------------------------------------------------------------

std::string report_rows;

void result(const char* requirement, const std::string& limit, const std::string& measured,
            bool passed) {
    printf("    %s: %s  (limit: %s)\n", requirement, measured.c_str(), limit.c_str());
    report_rows += format("| %s | %s | %s | %s |\n", requirement, limit.c_str(), measured.c_str(),
                          passed ? "PASS" : "FAIL");
    UT_CHECK(passed);
}

void write_report() {
    write_file(MODULE_DIR / "reports" / "test_report.md",
               "# Module 4 test report\n\n" +
                   format("%d checks, %d failed\n\n", ut_checks, ut_failed) +
                   "| ID | Limit | Measured | Result |\n|---|---|---|---|\n" + report_rows);
}

// --- Tools ---------------------------------------------------------------------------------------

using Commands = std::vector<std::pair<std::string, Value>>;

Trajectory running(const Commands& commands, const Model& model = {}) {
    Trajectory trajectory(CONFIG, model);
    for (auto& [parameter, value] : commands) {
        Decision d = trajectory.request(0, parameter, value);
        UT_CHECKF(d.accepted, "%s", d.reason.c_str());
    }
    return trajectory;
}

// Time at which the wave has counted `cycles` cycles.
double time_of_phase(const Trajectory& trajectory, double cycles, double low, double high) {
    for (int i = 0; i < 80; ++i) {
        double middle = (low + high) / 2;
        (trajectory.phase(middle) < cycles ? low : high) = middle;
    }
    return (low + high) / 2;
}

std::vector<std::string> lines_of(const fs::path& path) {
    std::istringstream file(read_file(path));
    std::vector<std::string> lines;
    for (std::string line; std::getline(file, line);)
        lines.push_back(line);
    return lines;
}

// What the contract's validator finds wrong with a message.
int problems_in(const std::string& message) {
    static uj_tok tokens[4096];
    uj_doc doc;
    uc_problem found[4];
    if (uj_parse(&doc, message.data(), message.size(), tokens, 4096) != UJ_OK)
        return 1;
    const int count = uc_validate(&doc, 0, found, 4);
    if (count)
        printf("    %s: %s\n", message.c_str(), found[0].text);
    return count;
}

// Runs one of the two programs on free ports; the test plays the other modules on `gateway` and
// `board`.
template <class Program>
struct Running {
    UdpSocket gateway{"127.0.0.1", 0}, board{"127.0.0.1", 0};
    Program program;
    std::atomic<bool> stop{false};
    std::thread thread;
    int requests = 0;

    // board_host "auto": the program learns the board's address from its status.
    explicit Running(const fs::path& model_file, const std::string& board_host = "127.0.0.1")
        : program(with_ports(model_file, board_host)), thread([this] { program.run(stop); }) {}
    ~Running() { finish(); }
    void finish() {
        stop = true;
        if (thread.joinable())
            thread.join();
    }
    Config with_ports(const fs::path& model_file, const std::string& board_host) {
        Config c = CONFIG;
        c.control_board_host = board_host;
        c.trajectory_port = c.model_port = 0;
        c.gateway_port = gateway.port();
        c.control_board_port = board.port();
        c.model_file = model_file;
        return c;
    }
    Ack send(const std::string& parameter, const Value& value) {
        std::string datagram;
        gateway.send(write_command(1, 0, ++requests, parameter, value), "127.0.0.1",
                     program.port());
        while (gateway.receive(datagram, 500)) {  // target_points arrive at the gateway too
            const Json message(datagram);
            if (read_header(message).type != "ack")
                continue;
            const Ack ack = read_ack(message);
            UT_CHECK(ack.request_id == requests);
            return ack;
        }
        return {};
    }
};

struct Arrival {
    double ms;
    std::string datagram;
};

void collect(UdpSocket& socket, std::vector<Arrival>& arrivals, double ms) {
    static const auto start = Clock::now();
    auto now = [] {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    };
    std::string datagram;
    for (double end = now() + ms; now() < end;)
        if (socket.receive(datagram, std::min(end - now(), 20.0)))
            arrivals.push_back({now(), datagram});
}

struct Stream {
    double rate, largest_gap;
};
Stream stream_of(const std::vector<Arrival>& arrivals) {
    double gap = 0;
    for (size_t i = 1; i < arrivals.size(); ++i)
        gap = std::max(gap, arrivals[i].ms - arrivals[i - 1].ms);
    return {1000.0 * (arrivals.size() - 1) / (arrivals.back().ms - arrivals.front().ms), gap};
}

struct Synthetic {
    std::vector<Run> runs = characterize(SYNTHETIC_RIG, CONFIG.rig), training, holdout;
    FitResult fit;
    fs::path model_file = TEMP / "model.json";
    Synthetic() {
        write_dataset(TEMP / "dataset.csv", runs);
        runs = read_dataset(TEMP / "dataset.csv");
        split_holdout(runs, 3, training, holdout);
        fit = fit_model(training);
        save_model(model_file, fit.model, "test", fit.json());
    }
};
const Synthetic& synthetic() {
    static const Synthetic s;
    return s;
}

// Largest error of the five fitted coefficients (%).
double worst_error(const Model& fitted) {
    double worst = 0;
    for (const auto& f : MODEL_FIELDS)
        worst = std::max(worst, 100 * std::fabs(fitted.*f.value / (SYNTHETIC_RIG.*f.value) - 1));
    return worst;
}

// --- The same answers as the Python code this replaces -------------------------------------------

// The file holds what the Python code answered to random commands: accepted or refused, the reason
// word for word, and the target points after it. The Python code had no shorter step for a dragged
// centre, so it is compared with that step as long as the normal one. It also took steps that swing
// past the heights asked for, where C++ lets the present step end first; the rest of such a run is
// not compared.
void test_python_reference(const fs::path& file) {
    UT_CASE("same answers as the Python version") {
        Config config = CONFIG;
        config.follow_step_min_s = config.centre_step_min_s;
        std::istringstream lines(read_file(file));
        std::optional<Trajectory> trajectory;
        int requests = 0, points = 0, different = 0, python_faults = 0;
        double worst = 0;
        bool skip = false;  // the rest of a run after such a change
        std::vector<std::string> all;
        for (std::string line; std::getline(lines, line);)
            all.push_back(line);
        for (size_t i = 0; i < all.size(); ++i) {
            const std::string& line = all[i];
            const Json json(line);
            auto r = json.root();
            const std::string op = r["op"].text();
            if (op == "new") {
                trajectory.emplace(config,
                                   std::get<bool>(r["rig"].value()) ? SYNTHETIC_RIG : Model{});
                skip = false;
            }
            if (skip)
                continue;
            if (op == "prune")
                trajectory->forget_before(r["t"].number());
            if (op == "request") {
                Decision d =
                    trajectory->request(r["t"].number(), r["param"].text(), r["value"].value());
                if (d.accepted && r["param"].text() == "centre" && trajectory->centre_waited()) {
                    ++python_faults;
                    skip = true;
                    continue;
                }
                bool same = Value(d.accepted) == r["ok"].value() &&
                            d.reason == r["reason"].text() && d.applied == r["applied"].value();
                if (!same && different++ < 5)
                    printf("    C++: %s\n    Python: %s\n", d.reason.c_str(), line.c_str());
                ++requests;
            }
            if (op == "point") {
                TargetPoint p = trajectory->point(r["t"].number());
                // The Python code also kept the part it read ahead for the feed-forward.
                const Model& model = trajectory->model();
                trajectory->sample(r["t"].number() + std::max(model.tau_bottom, model.tau_top));
                worst = std::max(worst, std::fabs(p.height - r["h"].number()));
                bool same = std::abs(p.feed_forward - r["ff"].whole()) <= 1 &&
                            p.assist == r["assist"].whole();
                if (!same && different++ < 5)
                    printf("    C++: %d %d   Python: %s\n", p.feed_forward, p.assist, line.c_str());
                ++points;
            }
        }
        printf(
            "    %d commands and %d target points compared, %d different, largest height "
            "difference %.1e mm; %d runs not compared after waiting for the step on its way\n",
            requests, points, different, worst, python_faults);
        UT_CHECK(requests > 100 && different == 0 && worst < 1e-6 && python_faults <= 3);
    }
}

// --- A dragged centre keeps up (the phone app's slider, the hand tracking)
// ------------------------

void test_dragged_centre() {
    UT_CASE("a dragged centre follows within a few tenths of a second") {
        // A finger moves the slider from 500 to 700 mm in 1 s; the app sends 20 heights a second.
        Trajectory trajectory = running({});
        const double start = 12;
        for (int i = 1; i <= 20; ++i) {
            Decision d = trajectory.request(start + 0.05 * i, "centre", 500.0 + 10 * i);
            UT_CHECKF(d.accepted, "%s", d.reason.c_str());
        }
        double lag_at_end = 700 - trajectory.sample(start + 1).position, arrived = 0;
        for (double t = start + 1; t < start + 5; t += 0.001) {
            if (std::fabs(trajectory.sample(t).position - 700) < 2) {
                arrived = t - (start + 1);
                break;
            }
        }
        printf("    when the finger stops: %.0f mm behind; within 2 mm %.2f s later\n", lag_at_end,
               arrived);
        UT_CHECK(arrived > 0 && arrived < 0.6);
        // A single change still takes the normal step.
        Trajectory single = running({});
        single.request(start, "centre", 700.0);
        UT_CHECK(single.events().back() - start >= CONFIG.centre_step_min_s - 1e-9);
    }
}

void test_whipped_centre() {
    UT_CASE("a finger whipping the slider up and down never sends the target out of the tube") {
        // As in the first test with M3's board: the app sends 20 heights a second, M4 hands out the
        // targets 200 ms ahead. Up and down between nearly the ends, faster and faster.
        Trajectory trajectory = running({});
        const double start = 12, low = CONFIG.usable_min + 10, high = CONFIG.usable_max - 10;
        double lowest = 1e9, highest = -1e9, next_send = start, next_hand_out = start;
        double finger_lowest = 1e9, finger_highest = -1e9;
        int refused = 0, sent = 0;
        for (double t = start; t < start + 20; t += 0.001) {
            if (t >= next_hand_out) {
                trajectory.sample(t + CONFIG.horizon_ms / 1000.0);
                next_hand_out += 1 / CONFIG.send_rate_hz;
            }
            if (t >= next_send && t < start + 18) {
                double frequency = 0.3 + 0.12 * (t - start);  // up to 2.5 Hz
                double finger = (low + high) / 2 +
                                (high - low) / 2 * std::sin(2 * PI * frequency * (t - start));
                refused += !trajectory.request(t, "centre", std::round(finger)).accepted;
                finger_lowest = std::min(finger_lowest, std::round(finger));
                finger_highest = std::max(finger_highest, std::round(finger));
                ++sent;
                next_send += 0.05;
            }
            double h = trajectory.sample(t).position;
            lowest = std::min(lowest, h);
            highest = std::max(highest, h);
        }
        printf(
            "    target between %.0f and %.0f mm, finger between %.0f and %.0f mm; %d of %d "
            "heights "
            "refused\n",
            lowest, highest, finger_lowest, finger_highest, refused, sent);
        // The target goes no further than the finger did: it never swings past it.
        UT_CHECK(lowest >= finger_lowest - 1 && highest <= finger_highest + 1);
        UT_CHECK(refused == 0);
    }
}

void test_hard_hand() {
    // Heights as a camera's hand tracking may send them, 60 a second, handed out as the program
    // does.
    std::mt19937 random(1);
    std::uniform_real_distribution<double> share(0, 1);
    std::normal_distribution<double> shake(0, 8);
    const double low = CONFIG.usable_min, high = CONFIG.usable_max;
    auto anywhere = [&] {
        return low + (high - low) * share(random);
    };
    auto inside = [&](double h) {
        return std::clamp(h, low, high);
    };
    double held = 500;
    using Hand = std::function<std::optional<double>(double)>;
    const std::vector<std::pair<const char*, Hand>> hands{
        {"a still hand that shakes",
         [&](double) {
             return inside(500 + shake(random));
         }},
        {"a hand whipped at 2 Hz",
         [&](double t) {
             return inside(500 + 430 * std::sin(4 * PI * t) + shake(random));
         }},
        {"a new height anywhere in every frame",
         [&](double) {
             return anywhere();
         }},
        {"end to end",
         [&](double t) {
             return std::fmod(t, 0.7) < 0.35 ? low : high;
         }},
        {"wrong detections now and then",
         [&](double t) {
             return share(random) < 0.05 ? anywhere() : 500 + 250 * std::sin(0.6 * PI * t);
         }},
        {"a hand that vanishes and comes back elsewhere",
         [&](double) -> std::optional<double> {
             if (share(random) < 0.08)
                 held = anywhere();
             return share(random) < 0.6 ? std::optional<double>(held) : std::nullopt;
         }},
    };
    UT_CASE("no hand, however wild, sends the target past the heights it asked for") {
        for (const Model& model : {Model{}, SYNTHETIC_RIG}) {
            for (auto& [name, hand] : hands) {
                Trajectory trajectory(CONFIG, model);
                double lowest = 500, highest = 500, past = 0, beyond = 0, next = 0;
                int refused = 0;
                for (int ms = 0; ms < 60000; ++ms) {
                    const double t = ms / 1000.0;
                    if (t >= next) {
                        for (int ahead = 0; ahead <= CONFIG.horizon_ms; ahead += 20)
                            trajectory.point(t + ahead / 1000.0);
                        next += 1 / CONFIG.send_rate_hz;
                    }
                    if (ms % 17 == 0) {
                        if (std::optional<double> h = hand(t)) {
                            refused += !trajectory.request(t, "centre", *h).accepted;
                            lowest = std::min(lowest, *h);
                            highest = std::max(highest, *h);
                        }
                    }
                    const Motion m = trajectory.sample(t);
                    past = std::max({past, lowest - m.position, m.position - highest});
                    const double rpm = model.required_rpm(m.acceleration, m.velocity);
                    beyond =
                        std::max({beyond, rpm - model.bottom_max_rpm, model.bottom_min_rpm - rpm});
                }
                if (past > 1 || beyond > 0 || refused > 0)
                    printf("    %s: %.0f mm past, %.0f rpm beyond the blower, %d refused\n", name,
                           past, beyond, refused);
                UT_CHECK(past <= 1 && beyond <= 0 && refused == 0);
            }
        }
    }
    UT_CASE("a wave up to the very end of the range is accepted at any moment of a centre change") {
        int refused = 0;
        for (int i = 0; i < 3000; ++i) {
            const double centre = 700 + i % 150;
            Trajectory trajectory =
                running({{"centre", 400.0}, {"upper_amplitude", 100.0}, {"mode", text("sine")}});
            trajectory.sample(12);
            refused += !trajectory.request(12, "centre", centre).accepted;
            const double t = 12 + 15 * share(random);
            trajectory.sample(t);
            refused += !trajectory.request(t, "upper_amplitude", high - centre).accepted;
        }
        UT_CHECKF(refused == 0, "%d refused", refused);
    }
    UT_CASE("waves started, changed and stopped under a moving hand stay in the usable range") {
        const char* modes[] = {"hold", "sine", "asymmetric"};
        double outside = 0;
        for (int run = 0; run < 120; ++run) {
            Trajectory trajectory(CONFIG, SYNTHETIC_RIG);
            double next = 0;
            for (int ms = 0; ms < 20000; ++ms) {
                const double t = ms / 1000.0;
                if (t >= next) {
                    trajectory.point(t + CONFIG.horizon_ms / 1000.0);
                    next += 1 / CONFIG.send_rate_hz;
                }
                if (ms % 50 == 0) {
                    const double kind = share(random);
                    if (kind < 0.75)
                        trajectory.request(t, "centre", anywhere());
                    else if (kind < 0.82)
                        trajectory.request(t, "mode", std::string(modes[random() % 3]));
                    else if (kind < 0.88)
                        trajectory.request(t, "frequency", 0.02 + 0.48 * share(random));
                    else
                        trajectory.request(t, kind < 0.94 ? "upper_amplitude" : "lower_amplitude",
                                           250 * share(random));
                }
                const double h = trajectory.sample(t).position;
                outside = std::max({outside, low - h, h - high});
            }
        }
        printf("    furthest outside the usable range: %.1f mm\n", outside);
        UT_CHECK(outside <= 1);
    }
}

void test_change_delay() {
    UT_CASE("a change starts right after the targets already handed out") {
        for (const Model& model : {Model{}, SYNTHETIC_RIG}) {
            Trajectory trajectory(CONFIG, model);
            const double horizon = CONFIG.horizon_ms / 1000.0, change = 10;
            // The board plays the newest message for every moment; so does `played`.
            std::map<long long, TargetPoint> played;
            auto message = [&](long long ms) {
                played.erase(played.lower_bound(ms), played.end());
                for (int ahead = 0; ahead <= CONFIG.horizon_ms; ahead += CONFIG.point_interval_ms)
                    played[ms + ahead] = trajectory.point((ms + ahead) / 1000.0);
            };
            for (int i = 0; i < 30; ++i)
                message(std::llround(1000 * (change - (29 - i) / CONFIG.send_rate_hz)));
            UT_CHECK(trajectory.request(change + 0.001, "centre", 700.0).accepted);
            UT_CHECK(trajectory.events()[trajectory.events().size() - 2] <=
                     change + horizon + 1e-9);
            for (int i = 1; i < 60; ++i)
                message(std::llround(1000 * (change + i / CONFIG.send_rate_hz)));
            // The feed-forward the board plays is still the speed the motion needs, in time.
            double worst = 0;
            for (auto& [ms, point] : played) {
                const Motion m = trajectory.sample(ms / 1000.0 + model.tau_bottom);
                const double needed =
                    model.required_rpm(m.acceleration, m.velocity) - model.hover_rpm;
                worst = std::max(worst, std::fabs(point.feed_forward - needed));
            }
            printf("    feed-forward played within %.1f rpm of the speed needed\n", worst);
            UT_CHECK(worst <= 0.51);  // whole rpm
        }
    }
}

// --- R4.1: targets match their formulas ----------------------------------------------------------

void test_formulas() {
    UT_CASE("R4.1 hold, sine and asymmetric targets match their formulas") {
        double worst = 0;
        auto compare = [&](Trajectory& trajectory, double t, double expected) {
            auto message = write_target_points(1, 0, {trajectory.point(t)});
            worst =
                std::max(worst, std::fabs(read_target_points(Json(message))[0].height - expected));
        };

        Trajectory hold = running({});
        for (double t = 0; t < 3; t += 0.007)
            compare(hold, t, 500);
        UT_CHECK(hold.request(3, "centre", 720.0).accepted);
        double start = hold.events()[0], end = hold.events()[1];
        for (double t = start; t < end + 1; t += 0.007) {
            double u = std::clamp((t - start) / (end - start), 0.0, 1.0);
            compare(hold, t,
                    500 + 220 * (10 * u * u * u - 15 * u * u * u * u + 6 * u * u * u * u * u));
        }

        struct Wave {
            const char* mode;
            double centre, upper, lower, frequency, ratio;
        };
        for (const Wave& w : std::vector<Wave>{{"sine", 500, 150, 150, 0.1, 1},
                                               {"sine", 300, 80, 80, 0.35, 1},
                                               {"sine", 640, 240, 240, 0.2, 1},
                                               {"sine", 420, 12.5, 12.5, 0.5, 1},
                                               {"asymmetric", 500, 120, 60, 0.2, 0.5},
                                               {"asymmetric", 600, 50, 150, 0.1, 2},
                                               {"asymmetric", 450, 200, 200, 0.15, 0.3},
                                               {"asymmetric", 520, 90, 30, 0.4, 1}}) {
            Trajectory wave = running({{"centre", w.centre},
                                       {"upper_amplitude", w.upper},
                                       {"lower_amplitude", w.lower},
                                       {"frequency", w.frequency},
                                       {"rise_fall_ratio", w.ratio},
                                       {"mode", text(w.mode)}});
            double begin = wave.events().back();
            double period = 1 / w.frequency;
            double rise = period * w.ratio / (1 + w.ratio);
            double trough = time_of_phase(wave, 1, begin,
                                          begin + 2 * period);  // steady from the first trough on
            double middle = w.centre + (w.upper - w.lower) / 2, half = (w.upper + w.lower) / 2;
            for (double t = trough + 0.001; t < trough + 3 * period; t += 0.003) {
                double s = std::fmod(t - trough, period);
                compare(wave, t,
                        s < rise ? middle - half * std::cos(PI * s / rise)
                                 : middle + half * std::cos(PI * (s - rise) / (period - rise)));
            }
        }
        result("R4.1", "largest deviation 0.1 mm", format("%.4f mm", worst), worst <= 0.1);
    }
}

// --- R4.2: no jump on a setting change -----------------------------------------------------------

void test_setting_changes() {
    UT_CASE("R4.2 a setting change adds no jump") {
        const Commands sine{{"frequency", 0.2}, {"mode", text("sine")}};
        const Commands asymmetric{
            {"frequency", 0.2}, {"rise_fall_ratio", 0.6}, {"mode", text("asymmetric")}};
        const std::vector<std::pair<Commands, std::vector<Change>>> cases{
            {{}, {{0, "centre", 700.0}}},
            {{}, {{0, "centre", 800.0}, {0.4, "centre", 300.0}}},
            {{},
             {{0, "centre", 540.0},
              {0.1, "centre", 580.0},
              {0.2, "centre", 620.0},
              {0.3, "centre", 660.0},
              {0.4, "centre", 640.0},
              {0.5, "centre", 560.0}}},
            {{}, {{0, "mode", text("sine")}}},
            {{}, {{0, "mode", text("asymmetric")}}},
            {{}, {{0, "centre", 650.0}, {0.3, "mode", text("sine")}}},
            {sine, {{0.3, "centre", 600.0}}},
            {sine, {{1.3, "upper_amplitude", 160.0}}},
            {sine, {{2.1, "upper_amplitude", 20.0}}},
            {sine, {{1.7, "frequency", 0.35}}},
            {sine, {{0.9, "frequency", 0.05}}},
            {sine, {{0.5, "frequency", 0.4}, {0.7, "frequency", 0.1}}},
            {sine, {{1.9, "mode", text("asymmetric")}}},
            {sine, {{1.4, "mode", text("hold")}}},
            {sine, {{0.7, "mode", text("game")}}},
            {asymmetric, {{0.6, "upper_amplitude", 150.0}}},
            {asymmetric, {{2.2, "lower_amplitude", 40.0}}},
            {asymmetric, {{1.1, "rise_fall_ratio", 0.3}}},
            {asymmetric, {{3.3, "frequency", 0.3}}},
            {asymmetric, {{0.8, "top_assist", 1000LL}}},
            {asymmetric, {{0.2, "mode", text("sine")}}},
            {asymmetric, {{2.9, "mode", text("hold")}}},
        };
        const double dt = 0.001, eps = 1e-6;
        double step = 0, velocity_step = 0, phase_jump = 0;
        for (auto& [setup, changes] : cases) {
            Trajectory trajectory = running(setup);
            Motion before = trajectory.sample(0);
            size_t next = 0;
            for (double t = dt; t < 40; t += dt) {
                if (next < changes.size() && t >= 12 + changes[next].time) {
                    const Change& change = changes[next++];
                    Decision d = trajectory.request(t - dt, change.parameter, change.value);
                    UT_CHECKF(d.accepted, "%s", d.reason.c_str());
                    // the phase keeps counting
                    if (change.parameter == "frequency" && !setup.empty()) {
                        double at = trajectory.events()[trajectory.events().size() - 2];
                        double across = trajectory.phase(at + eps) - trajectory.phase(at - eps);
                        double nearby = trajectory.phase(at - eps) - trajectory.phase(at - 3 * eps);
                        phase_jump = std::max(phase_jump, std::fabs(across - nearby));
                    }
                }
                Motion now = trajectory.sample(t);
                step = std::max(step,
                                std::fabs(now.position - before.position - before.velocity * dt));
                double explained =
                    1.05 * dt *
                    std::max(std::fabs(now.acceleration), std::fabs(before.acceleration));
                velocity_step =
                    std::max(velocity_step, std::fabs(now.velocity - before.velocity) - explained);
                before = now;
            }
        }
        result("R4.2", "added step 2 mm; velocity step 0.1 mm/s; phase jump 1e-6 cycles",
               format("%d changes: %.4f mm; %.4f mm/s; %.1e cycles", int(cases.size()), step,
                      velocity_step, phase_jump),
               step <= 2 && velocity_step <= 0.1 && phase_jump <= 1e-6);

        // Targets already handed out stay the same after a change.
        Trajectory trajectory = running(sine);
        std::vector<double> first;
        for (double t = 0; t < 8.2; t += 0.004)
            first.push_back(trajectory.sample(t).position);
        for (auto& [parameter, value] : Commands{{"frequency", 0.4},
                                                 {"upper_amplitude", 30.0},
                                                 {"centre", 620.0},
                                                 {"mode", text("hold")}}) {
            UT_CHECK(trajectory.request(8, parameter, value).accepted);
        }
        bool same = true;
        size_t i = 0;
        for (double t = 0; t < 8.2; t += 0.004)
            same &= trajectory.sample(t).position == first[i++];
        UT_CHECK(same);
    }
}

// --- R4.3: impossible settings are refused -------------------------------------------------------

void test_refusals() {
    UT_CASE("R4.3 impossible settings are refused with a reason") {
        const Commands sine{{"rise_fall_ratio", 1.0}, {"frequency", 0.2}, {"mode", text("sine")}};
        const Commands fast{
            {"frequency", 0.5}, {"rise_fall_ratio", 1.0}, {"mode", text("asymmetric")}};
        struct Case {
            const Commands& setup;
            const char* parameter;
            Value value;
            const char* words;
        };
        const std::vector<Case> cases{
            {sine, "centre", 990.0, "outside the usable range"},
            {sine, "centre", 10.0, "outside the usable range"},
            {sine, "centre", 900.0, "above the usable maximum"},
            {sine, "centre", 120.0, "below the usable minimum"},
            {sine, "centre", text("high"), "must be a number"},
            {sine, "upper_amplitude", 460.0, "above the usable maximum"},
            {sine, "upper_amplitude", -5.0, "must not be negative"},
            {sine, "upper_amplitude", 2000.0, "larger than the usable range"},
            {sine, "frequency", 0.8, "outside the offered range"},
            {sine, "frequency", 0.0, "outside the offered range"},
            {sine, "frequency", -0.2, "outside the offered range"},
            {sine, "mode", text("square"), "unknown mode"},
            {sine, "rise_fall_ratio", 0.01, "outside the range"},
            {sine, "rise_fall_ratio", 50.0, "outside the range"},
            {sine, "top_assist", 1500LL, "outside the range"},
            {sine, "controller_gain", 3.0, "unknown parameter"},
            {fast, "rise_fall_ratio", 0.1, "acceleration"},
            {fast, "upper_amplitude", 350.0, "acceleration"},
            {fast, "lower_amplitude", 320.0, "acceleration"},
            {fast, "lower_amplitude", 460.0, "below the usable minimum"}};
        // The contract's words for a refusal that M4 may give.
        const std::string REASONS =
            " unknown_param out_of_range not_a_number unknown_command infeasible ";
        Running<TrajectoryProgram> live(TEMP / "missing.json");
        int refused = 0, over_udp = 0;
        double deviation = 0;
        for (const Case& c : cases) {
            Trajectory asked = running(c.setup), untouched = running(c.setup);
            asked.sample(17.3);
            untouched.sample(17.3);
            Decision d = asked.request(17.3, c.parameter, c.value);
            UT_CHECKF(contains(d.reason, c.words), "%s", d.reason.c_str());
            refused += !d.accepted;
            for (double t = 17.3; t < 37; t += 0.005) {
                deviation = std::max(
                    deviation, std::fabs(asked.sample(t).position - untouched.sample(t).position));
            }
            for (auto& [parameter, value] : c.setup)
                UT_CHECK(live.send(parameter, value).accepted);
            Ack ack = live.send(c.parameter, c.value);
            over_udp +=
                !ack.accepted && !ack.detail.empty() && contains(REASONS, " " + ack.reason + " ");
        }
        for (const Value& bad : {Value(), Value(true), Value(std::nan("")), Value(HUGE_VAL)})
            UT_CHECK(!running(sine).request(0, "frequency", bad).accepted);
        result("R4.3", "20 of 20 refused with a reason; the target does not change",
               format("%d of 20 refused, %d of 20 answered over UDP; target changed by %g mm",
                      refused, over_udp, deviation),
               cases.size() == 20 && refused == 20 && over_udp == 20 && deviation == 0);
    }
}

void test_rig_limits() {
    UT_CASE("R4.3 on the rig no wave is faster than the control board moves its target") {
        const Config rig = load_config();
        const double most = rig.wave_speed_max;
        UT_CHECK(most > 0);
        // Every accepted wave is flown for two periods and measured.
        int flown = 0, too_fast = 0;
        double fastest = 0;
        for (const char* mode : {"sine", "asymmetric"}) {
            for (double frequency : {0.05, 0.1, 0.15, 0.2, 0.3}) {
                for (double amplitude : {30.0, 60.0, 100.0, 150.0, 250.0}) {
                    for (double ratio : {0.2, 0.5, 1.0}) {
                        Trajectory wave(rig, {});
                        for (auto& [parameter, value] : Commands{{"frequency", frequency},
                                                                 {"upper_amplitude", amplitude},
                                                                 {"lower_amplitude", amplitude},
                                                                 {"rise_fall_ratio", ratio}}) {
                            UT_CHECK(wave.request(0, parameter, value).accepted);
                        }
                        const Decision answer = wave.request(0, "mode", text(mode));
                        if (!answer.accepted) {
                            UT_CHECKF(contains(answer.reason, format("at most %g mm/s", most)),
                                      "%s", answer.reason.c_str());
                            ++too_fast;
                            continue;
                        }
                        ++flown;
                        for (double t = 0; t < 2 / frequency; t += 0.02)
                            fastest = std::max(fastest, std::fabs(wave.sample(t).velocity));
                    }
                }
            }
        }
        UT_CHECKF(flown > 0 && too_fast > 0, "%d flown, %d refused", flown, too_fast);
        result(
            "R4.3", format("no wave above %g mm/s with config/m4.toml", most),
            format("fastest of %d accepted waves %.1f mm/s; %d refused", flown, fastest, too_fast),
            fastest <= most + 0.01);

        // The frequency named in the refusal is accepted.
        Config slow = rig;
        slow.wave_speed_max = 100;
        Trajectory sine(slow, {});
        const std::string reason = sine.request(0, "mode", text("sine")).reason;
        UT_CHECKF(contains(reason, "188 mm/s") && contains(reason, "up to 0.10 Hz"), "%s",
                  reason.c_str());
        UT_CHECK(sine.request(0, "frequency", 0.1).accepted);
        UT_CHECK(sine.request(0, "mode", text("sine")).accepted);
        sine.sample(12);
        // In the middle of the wave a faster one is refused and the wave goes on.
        UT_CHECK(!sine.request(12, "frequency", 0.15).accepted);
        UT_CHECK(sine.settings().frequency == 0.1 && sine.settings().mode == "sine");
    }
    UT_CASE("on the rig the heights stay where the control board flies") {
        const Config rig = load_config();
        Trajectory hold(rig, {});
        for (double height : {rig.usable_min, rig.usable_max})
            UT_CHECK(hold.request(0, "centre", height).accepted);
        for (double height : {rig.usable_min - 10, rig.usable_max + 10})
            UT_CHECK(
                contains(hold.request(0, "centre", height).reason, "outside the usable range"));
    }
}

// --- R4.4: steady target stream ------------------------------------------------------------------

void test_board_address() {
    UT_CASE("the targets go to the address the board's status comes from") {
        // On the rig the board gets its address from DHCP: control_board_host = "auto".
        Running<TrajectoryProgram> live(TEMP / "missing.json", "auto");
        auto targets = [&] {
            std::vector<Arrival> arrivals;
            collect(live.board, arrivals, 300);
            return std::count_if(arrivals.begin(), arrivals.end(), [](const Arrival& a) {
                return read_header(Json(a.datagram)).type == "target_points";
            });
        };
        UT_CHECK(targets() == 0);  // nobody knows where the board is yet
        live.board.send(write_status(Status{}), "127.0.0.1", live.program.port());
        UT_CHECK(targets() >= 7);  // 30 a second
    }
}

void test_target_stream() {
    UT_CASE("R4.4 targets are sent steadily and far enough ahead") {
        const double seconds = LONG ? 600 : 20;
        const Commands changes{{"frequency", 0.25},          {"mode", text("sine")},
                               {"upper_amplitude", 140.0},   {"centre", 560.0},
                               {"mode", text("asymmetric")}, {"rise_fall_ratio", 0.5},
                               {"frequency", 0.15},          {"mode", text("hold")}};
        Running<TrajectoryProgram> live(TEMP / "missing.json");
        std::vector<Arrival> arrivals;
        collect(live.board, arrivals, 500);
        arrivals.clear();
        for (auto& [parameter, value] : changes) {
            collect(live.board, arrivals, 1000 * seconds / changes.size());
            live.gateway.send(write_command(1, 0, ++live.requests, parameter, value), "127.0.0.1",
                              live.program.port());
        }
        collect(live.board, arrivals, 300);
        live.finish();
        UT_CHECK(live.program.accepted == int(changes.size()));

        std::map<long long, double> sent;  // height by time: messages that overlap must agree
        double disagreement = 0;
        long long reach = 1000;
        for (auto& arrival : arrivals) {
            const Json message(arrival.datagram);
            auto points = read_target_points(message);
            reach = std::min(reach, points.back().t_ms - read_header(message).t_ms);
            for (auto& p : points) {
                disagreement =
                    std::max(disagreement,
                             std::fabs(sent.emplace(p.t_ms, p.height).first->second - p.height));
            }
        }
        Stream stream = stream_of(arrivals);
        result("R4.4",
               "30.0 +/- 0.1 messages/s; 200 ms ahead; no gap above 50 ms; messages agree within "
               "0.01 mm",
               format("%.0f s: %.2f messages/s; %lld ms ahead; largest gap %.1f ms; %.3f mm",
                      seconds, stream.rate, reach, stream.largest_gap, disagreement),
               std::fabs(stream.rate - 30) <= 0.1 && reach >= 200 && stream.largest_gap <= 50 &&
                   disagreement <= 0.0101);
    }
}

// --- R4.5 and R4.6: model fit --------------------------------------------------------------------

// 20 s of a flight under a height controller, one sample every 0.1 s: a slow wave around 500 mm in
// air that is never quite the same, so the hover throttle wanders by about 1 %.
Run recorded_flight(const Model& motor, int number, Random& random) {
    constexpr double DT = 0.01;
    Run run;
    run.number = number;
    run.test = "flight";
    Plant plant{motor, CONFIG.rig, {500, 0, 0, motor.hover_rpm}, motor.hover_rpm};
    double wander = 0, integral = 0, measured = 500, slope = 0;
    for (int i = 0; i < 2000; ++i) {
        const double t = i * DT;
        const double target = 500 + (number % 2 ? 150 * std::sin(2 * PI * t / 15 + number) : 0);
        const double before = measured;
        measured = plant.ball.height + random.normal(1);
        slope += 0.15 * ((measured - before) / DT - slope);
        integral += 0.3 * (target - measured) * DT;
        const double throttle =
            std::clamp(motor.hover_rpm + 0.85 * (target - measured) + integral - 0.5 * slope,
                       motor.bottom_min_rpm, motor.bottom_max_rpm);
        if (i % 10 == 0) {
            run.time.push_back(t);
            run.wanted_rpm.push_back(std::nearbyint(throttle));
            run.bottom_rpm.push_back(std::nearbyint(throttle));
            run.top_power.push_back(0);
            run.height.push_back(std::nearbyint(measured));
        }
        wander += -wander * DT / 8 + random.normal(16 * std::sqrt(2 * DT / 8));
        plant.model.hover_rpm = motor.hover_rpm + wander;
        plant.step(throttle, 0, DT);
    }
    return run;
}

// 20 s of a fast sine as the control board flies it: the throttle the movement needs, sent ahead by
// the motor's lag, and a weak controller against the noise.
Run fast_sine(const Model& motor, int number, double period_s, double amplitude, Random& random) {
    constexpr double DT = 0.01;
    const double w = 2 * PI / period_s;
    auto needed = [&](double t) {
        const double s = std::sin(w * t);
        return motor.required_rpm(-amplitude * w * w * s, amplitude * w * std::cos(w * t));
    };
    Run run;
    run.number = number;
    run.test = "flight";
    Plant plant{motor, CONFIG.rig, {500, amplitude * w, 0, needed(0)}, needed(0)};
    for (int i = 0; i < 2000; ++i) {
        const double t = i * DT;
        const double measured = plant.ball.height + random.normal(1);
        const double throttle = std::clamp(
            needed(t + motor.tau_bottom) + 0.5 * (500 + amplitude * std::sin(w * t) - measured),
            motor.bottom_min_rpm, motor.bottom_max_rpm);
        run.time.push_back(t);
        run.wanted_rpm.push_back(throttle);
        run.bottom_rpm.push_back(throttle);
        run.top_power.push_back(0);
        run.height.push_back(measured);
        plant.step(throttle, 0, DT);
    }
    return run;
}

// The logs of the real rig in reports/archive. The build unpacks them.
std::vector<fs::path> rig_logs() {
    std::vector<fs::path> logs;
    for (auto& entry : fs::recursive_directory_iterator(fs::u8path(M4_RIG_FLIGHTS)))
        if (entry.path().extension() == ".log")
            logs.push_back(entry.path());
    std::sort(logs.begin(), logs.end());
    return logs;
}

std::vector<Run> recorded_flights() {  // as `m4 rig-log` cuts them into runs
    std::vector<Run> runs;
    for (const fs::path& log : rig_logs())
        for (const RigFlight& flight : read_rig_log(log, 5))
            if (flight.problem.empty())
                runs.insert(runs.end(), flight.runs.begin(), flight.runs.end());
    return runs;
}

void test_fit() {
    UT_CASE("R4.5 the fit recovers known coefficients") {
        double worst = worst_error(synthetic().fit.model);
        for (unsigned seed : {1u, 2u, 3u}) {
            worst = std::max(
                worst, worst_error(fit_model(characterize(SYNTHETIC_RIG, CONFIG.rig, seed)).model));
        }
        worst = std::max(
            worst, worst_error(fit_model(characterize(SYNTHETIC_RIG, CONFIG.rig, 7, 4.5)).model));
        UT_CHECK(worst_error(Model{}) > 10);  // the start values alone would fail
        result("R4.5", "every coefficient within 10 %",
               format("5 noisy datasets: largest error %.2f %%", worst), worst <= 10);
    }
    UT_CASE("a weak top blower does not stop the fit") {
        // The first step from the start values takes its strength to the limit 0, where its lag
        // changes nothing: found with the dataset of M1's tool (180 rpm at full power).
        Model weak = SYNTHETIC_RIG;
        weak.hover_rpm = 3000;
        weak.terminal_velocity = 2500;
        weak.top_gain_rpm = 180;
        weak.tau_top = 0.03;
        for (unsigned seed : {1u, 2u, 3u}) {
            const Model m = fit_model(characterize(weak, CONFIG.rig, seed)).model;
            UT_CHECKF(std::fabs(m.hover_rpm / 3000 - 1) < 0.01, "%.1f", m.hover_rpm);
            UT_CHECKF(std::fabs(m.terminal_velocity / 2500 - 1) < 0.1, "%.1f", m.terminal_velocity);
            UT_CHECKF(std::fabs(m.top_gain_rpm / 180 - 1) < 0.1, "%.1f", m.top_gain_rpm);
        }
        // Without any effect of the top blower the ball is still fitted, and the model file can be
        // read again.
        weak.top_gain_rpm = 0;
        for (unsigned seed : {1u, 2u, 3u}) {
            const FitResult none = fit_model(characterize(weak, CONFIG.rig, seed));
            UT_CHECKF(std::fabs(none.model.hover_rpm / 3000 - 1) < 0.01, "%.1f",
                      none.model.hover_rpm);
            UT_CHECKF(none.model.top_gain_rpm < 10, "%.1f", none.model.top_gain_rpm);
            save_model(TEMP / "no_top_blower.json", none.model, "test", none.json());
            UT_CHECK(load_model(TEMP / "no_top_blower.json").hover_rpm == none.model.hover_rpm);
        }
    }
    UT_CASE("the fit finds a hover throttle far from its start value") {
        // Recordings of ordinary flights at the numbers of the brushless motor: it hovers at 1656
        // where the start value is 3000. From there the search stopped at a wrong answer in most
        // recordings of 20 s and longer.
        Model motor = SYNTHETIC_RIG;
        motor.hover_rpm = 1656;
        motor.terminal_velocity = 2800;
        motor.tau_bottom = 0.3;
        motor.bottom_min_rpm = 1200;
        motor.bottom_max_rpm = 2200;
        for (unsigned seed : {1u, 2u, 3u, 4u}) {
            std::vector<Run> flights;
            Random random(seed);
            for (int number = 1; number <= 9; ++number)
                flights.push_back(recorded_flight(motor, number, random));
            std::vector<Run> training, holdout;
            split_holdout(flights, 3, training, holdout);
            const Model m = fit_model(training).model;
            UT_CHECKF(std::fabs(m.hover_rpm / 1656 - 1) < 0.02, "%.1f", m.hover_rpm);
            const double error = prediction_error(m, holdout);
            UT_CHECKF(error <= 50, "%.1f mm", error);
        }
    }
    UT_CASE("fast sines show how the throttle acts on the air and what a moving ball loses") {
        const Model& rig = RIG_LIKE;
        for (unsigned seed : {1u, 2u, 3u}) {
            Random random(seed);
            std::vector<Run> flights{recorded_flight(rig, 1, random),
                                     recorded_flight(rig, 2, random)};
            const Model slow = fit_model(flights).model;
            UT_CHECK(slow.throttle_gain == 1 && slow.moving_loss == 0);
            flights = {fast_sine(rig, 1, 2, 300, random), fast_sine(rig, 2, 1.5, 150, random),
                       fast_sine(rig, 3, 3, 250, random)};
            const Model m = fit_model(flights).model;
            for (auto value : {&Model::hover_rpm, &Model::terminal_velocity, &Model::tau_bottom,
                               &Model::throttle_gain, &Model::moving_loss})
                UT_CHECKF(std::fabs(m.*value / (rig.*value) - 1) < 0.1, "%.4f instead of %.4f",
                          m.*value, rig.*value);
        }
    }
    UT_CASE("R4.6 the fitted model predicts runs it has not seen") {
        const auto& s = synthetic();
        double error = prediction_error(s.fit.model, s.holdout);
        result("R4.6", "50 mm RMS over 2 s", format("%.1f mm on synthetic data", error),
               error <= 50);
        Model wrong = s.fit.model;
        wrong.hover_rpm *= 1.2;
        UT_CHECK(prediction_error(wrong, s.holdout) > 50);
        auto on_the_rig = [](const std::vector<Run>& runs, const char* source) {
            std::vector<Run> training, holdout;
            split_holdout(runs, 3, training, holdout);
            const Model fitted = fit_model(training, CONFIG.camera_delay_s).model;
            const double measured = prediction_error(fitted, holdout, CONFIG.camera_delay_s);
            result("R4.6", "50 mm RMS over 2 s",
                   format("%.1f mm on %s: %d runs kept back of %d", measured, source,
                          int(holdout.size()), int(runs.size())),
                   measured <= 50);
        };
        on_the_rig(recorded_flights(), "the rig's flights of 30 December 2026");
        if (const char* dataset = std::getenv("M4_RIG_DATASET"))
            on_the_rig(read_dataset(dataset), "the dataset M4_RIG_DATASET");
    }
    UT_CASE("the fit says how far it can be trusted") {
        const FitResult& good = synthetic().fit;
        UT_CHECK(good.mismatch() < 1.5 && good.notes.empty() && good.relative_error.size() == 5);
        UT_CHECK(good.height_noise > 1 && good.height_noise < 2);  // the synthetic noise is 1.5 mm
        for (auto& [name, error] : good.relative_error)
            UT_CHECK(error > 0 && error < 0.05);

        // A rig whose hover speed drifts by 1 % between runs is not the model: the fit must notice.
        Model warm = SYNTHETIC_RIG;
        Model cold = SYNTHETIC_RIG;
        warm.hover_rpm *= 1.01;
        cold.hover_rpm *= 0.99;
        auto drifting = characterize(warm, CONFIG.rig, 7);
        auto other = characterize(cold, CONFIG.rig, 8);
        for (size_t i = 1; i < drifting.size(); i += 2)
            drifting[i] = other[i];
        FitResult bad = fit_model(drifting);
        UT_CHECK(bad.mismatch() > 3 && contains(bad.notes.back(), "does not follow the model"));

        // Heights that arrive 40 ms late spoil the fit, unless the delay is undone.
        auto late = synthetic().training;
        for (Run& run : late) {
            const auto heights = run.height;
            for (size_t i = 0; i < heights.size() && run.has_ball(); ++i) {
                double at = std::max(0.0, i - 0.040 * 60);
                size_t k = std::min(size_t(at), heights.size() - 2);
                run.height[i] = heights[k] + (heights[k + 1] - heights[k]) * (at - k);
            }
        }
        UT_CHECK(worst_error(fit_model(late, 0.040).model) < 10);
        UT_CHECK(worst_error(fit_model(late).model) > 10);

        std::vector<Run> no_top, no_ball;
        for (const Run& run : synthetic().runs) {
            if (run.test != "top_assist")
                no_top.push_back(run);
            if (!run.has_ball())
                no_ball.push_back(run);
        }
        FitResult without_top = fit_model(no_top);
        UT_CHECK(!without_top.has("top_gain_rpm") &&
                 without_top.model.top_gain_rpm == Model{}.top_gain_rpm);
        UT_CHECK(contains(error_of([&] { fit_model(no_ball); }), "no run with ball heights"));
        write_file(TEMP / "bad.csv", "run,test,t_ms\n1,speed_step,0\n");
        UT_CHECK(contains(error_of([] { read_dataset(TEMP / "bad.csv"); }), "missing the column"));
    }
}

void test_rig_log() {
    UT_CASE("flight logs of the rig become runs for the fit") {
        // Not part of a flight: the line before the lift and the one damaged on the way.
        const std::string start =
            "1.0,500,22,1080.00,1080.00,1080.00\nTOP KALKTI, gaz 1105.30 us, ";
        auto lines = [](double from, double to) {
            std::string text;
            for (double t = from; t < to - 0.05; t += 0.1)
                text += format("%.1f,500,510,1100.50,1101.00,1100.00\r\n", t);
            return text;
        };
        const std::string capped = start + "KAPAKLI ayari\n", open = start + "KAPAKSIZ ayari\n";
        write_file(TEMP / "rig.log",
                   capped + lines(10, 17) + "17.0,500,5101100.50,1101.00\nHEDEF 50 cm\n" +
                       lines(17.1, 20) + "DURDU (dugme)\n" + lines(20, 30) +  // a normal flight
                       open + lines(40, 50) + "DURDU (dugme)\n" + capped + lines(50, 60) +
                       "HAT UYARISI: M1 120 ms sustu, ucus suruyor\nDURDU (dugme)\n" + capped +
                       lines(60, 70) + "UCUS DURDU: M1'den ses kesildi\n");
        const auto flights = read_rig_log(TEMP / "rig.log", 5);
        UT_CHECK(flights.size() == 4);
        UT_CHECK(flights[0].problem.empty() && flights[0].runs.size() == 2);
        UT_CHECK(contains(flights[1].problem, "cap"));
        UT_CHECK(contains(flights[2].problem, "silent"));
        UT_CHECK(contains(flights[3].problem, "fault"));
        const Run& run = flights[0].runs[0];
        UT_CHECK(run.time.front() == 10 && run.height.front() == 510);
        UT_CHECK(std::fabs(run.wanted_rpm.front() - 2010) < 1e-6 &&
                 std::fabs(run.bottom_rpm.front() - 2020) < 1e-6);

        // The rounded time stands still for a line now and then; the lines are 0.1 s apart anyway.
        std::string rounded_times = capped + lines(10, 14);
        rounded_times.replace(rounded_times.find("12.2,"), 5, "12.1,");
        write_file(TEMP / "rig.log", rounded_times);
        const Run whole = read_rig_log(TEMP / "rig.log", 5)[0].runs.at(0);
        UT_CHECK(whole.time.size() == 40);
        for (size_t i = 1; i < whole.time.size(); ++i)
            UT_CHECKF(std::fabs(whole.time[i] - whole.time[i - 1] - 0.1) < 1e-6,
                      "%.3f s then %.3f s", whole.time[i - 1], whole.time[i]);
    }
}

// --- R4.7: feed-forward --------------------------------------------------------------------------

void test_feed_forward() {
    UT_CASE("R4.7 feed-forward lowers the tracking error") {
        std::string measured;
        bool all_better = true;
        auto compare = [&](const Model& model, const std::vector<Change>& changes) {
            Flight flight;
            flight.changes = changes;
            flight.noise_mm = 1;
            flight.seed = 7;
            double with = simulate(CONFIG, model, SYNTHETIC_RIG, flight).tracking_error(15);
            flight.feed_forward = false;
            double without = simulate(CONFIG, model, SYNTHETIC_RIG, flight).tracking_error(15);
            all_better &= with < without;
            measured +=
                format("%s%.1f mm with, %.1f without", measured.empty() ? "" : "; ", with, without);
        };
        const Model& fitted = synthetic().fit.model;
        Model off = fitted;  // the benefit does not need a perfect model
        off.terminal_velocity *= 1.15;
        off.tau_bottom *= 0.85;
        const std::vector<Change> sine{{0, "frequency", 0.3}, {0, "mode", text("sine")}};
        compare(fitted, sine);
        compare(fitted,
                {{0, "upper_amplitude", 60.0}, {0, "frequency", 0.5}, {0, "mode", text("sine")}});
        compare(
            fitted,
            {{0, "frequency", 0.25}, {0, "rise_fall_ratio", 0.4}, {0, "mode", text("asymmetric")}});
        compare(off, sine);
        result("R4.7", "lower RMS error with feed-forward", measured, all_better);

        for (const Frame& f : simulate(CONFIG, fitted, SYNTHETIC_RIG, Flight{})
                                  .frames) {  // a steady hold needs none
            if (f.feed_forward != 0 || f.assist != 0) {
                UT_CHECK(!"feed-forward in a steady hold");
                break;
            }
        }
    }
}

// --- R4.8: no model file -------------------------------------------------------------------------

void test_missing_model_file() {
    UT_CASE("R4.8 without a model file the programs still run") {
        // Feed-forward of a steady sine, worked out by hand with the built-in model.
        Running<TrajectoryProgram> live(TEMP / "missing.json");
        for (auto& [parameter, value] :
             Commands{{"upper_amplitude", 60.0}, {"frequency", 0.5}, {"mode", text("sine")}}) {
            UT_CHECK(live.send(parameter, value).accepted);
        }
        std::vector<Arrival> arrivals;
        collect(live.board, arrivals, 3500);
        arrivals.clear();
        collect(live.board, arrivals, 2500);
        const Model builtin;
        const double w = 2 * PI * 0.5;
        std::map<long long, TargetPoint> points;
        for (auto& arrival : arrivals)
            for (auto& p : read_target_points(Json(arrival.datagram)))
                points[p.t_ms] = p;
        // The received sine is h = 500 + a cos(wt) + b sin(wt): a and b from a least-squares fit.
        double cc = 0, cs = 0, ss = 0, ch = 0, sh = 0, worst = 0;
        for (auto& [t, p] : points) {
            double c = std::cos(w * t / 1000), s = std::sin(w * t / 1000), h = p.height - 500;
            cc += c * c;
            cs += c * s;
            ss += s * s;
            ch += c * h;
            sh += s * h;
        }
        const double phase = std::atan2(-(cc * sh - cs * ch), -(ss * ch - cs * sh));
        for (auto& [t, p] : points) {
            double angle = w * (t / 1000.0 + builtin.tau_bottom) - phase;
            double expected =
                builtin.required_rpm(60 * w * w * std::cos(angle), 60 * w * std::sin(angle)) -
                builtin.hover_rpm;
            worst = std::max(worst, std::fabs(p.feed_forward - expected));
        }

        Running<ModelProgram> ghost(TEMP / "missing.json");
        for (int i = 0; i < 90; ++i) {
            Status s;
            s.header = {"status", "m3", 1, 33 * i};
            s.height = 500;
            s.bottom_rpm = 3000;
            ghost.board.send(write_status(s), "127.0.0.1", ghost.program.port());
        }
        std::vector<Arrival> heights;
        collect(ghost.gateway, heights, 300);
        ghost.finish();
        result(
            "R4.8",
            "targets go on with the built-in model (feed-forward within 2 rpm); no ghost ball",
            format(
                "%d messages in 2.5 s, feed-forward within %.1f rpm; %d model_height for %d status",
                int(arrivals.size()), worst, int(heights.size()), ghost.program.received),
            arrivals.size() >= 70 && worst <= 2 && heights.empty() && ghost.program.received == 90);

        write_file(TEMP / "broken.json", "{\"format\": \"something else\"}");
        bool found = true;
        UT_CHECK(load_model_or_builtin(TEMP / "broken.json", found).hover_rpm ==
                     builtin.hover_rpm &&
                 !found);
    }
}

// --- R4.9: ghost ball ----------------------------------------------------------------------------

Flight wave_flight(double seconds) {
    Flight flight;
    flight.duration_s = seconds;
    flight.from_grille = flight.record = true;
    flight.changes = {{2, "frequency", 0.3}, {2, "mode", text("sine")}};
    return flight;
}

void test_ghost_ball() {
    UT_CASE("R4.9 the ghost ball follows the model") {
        // A flight is replayed into the running program; its answers are compared with the offline
        // ones.
        const Model model = load_model(synthetic().model_file);
        const auto flight = simulate(CONFIG, model, SYNTHETIC_RIG, wave_flight(LONG ? 75 : 22));
        GhostBall offline(CONFIG, model);
        std::vector<double> expected;
        for (const Status& s : flight.statuses)
            if (auto height = offline.update(s))
                expected.push_back(*height);
        Running<ModelProgram> live(synthetic().model_file);
        std::vector<Arrival> arrivals;
        const auto start = Clock::now();
        for (const Status& s : flight.statuses) {
            live.board.send(write_status(s), "127.0.0.1", live.program.port());
            double due = s.header.t_ms - flight.statuses[0].header.t_ms + 33;
            collect(live.gateway, arrivals,
                    due - std::chrono::duration<double, std::milli>(Clock::now() - start).count());
        }
        double worst = arrivals.size() == expected.size() ? 0 : 1e9;
        for (size_t i = 0; i < std::min(arrivals.size(), expected.size()); ++i) {
            worst = std::max(worst,
                             std::fabs(read_model_height(Json(arrivals[i].datagram)).value_or(1e9) -
                                       expected[i]));
        }
        result("R4.9", "within 1 mm of the offline result, 30.0 +/- 0.1 per second",
               format("%d heights, largest difference %.2f mm, %.2f per second",
                      int(arrivals.size()), worst, stream_of(arrivals).rate),
               worst <= 1 && std::fabs(stream_of(arrivals).rate - 30) <= 0.1);
    }
    UT_CASE("R4.9 the ghost ball lies on the true ball when the model is the plant") {
        double worst = 0, after_restart = 0;
        const auto flight = simulate(CONFIG, SYNTHETIC_RIG, SYNTHETIC_RIG, wave_flight(24));
        for (auto& [frame, height] : flight.ghost)
            worst = std::max(worst, std::fabs(height - flight.frames[frame].height));
        // Push the prediction far away every 40 messages: it must restart with the ball's velocity.
        GhostBall ghost(CONFIG, SYNTHETIC_RIG);
        for (size_t i = 0; i < flight.statuses.size(); ++i) {
            if (i > 150 && i % 40 == 0)
                ghost.ball->height += 300;
            auto height = ghost.update(flight.statuses[i]);
            if (i > 160 && i % 40 <= 10) {
                after_restart =
                    std::max(after_restart, std::fabs(*height - flight.frames[2 * i].height));
            }
        }
        // status holds every second throttle value of the controller: the start of a wave, where
        // the throttle jumps, leaves about 10 mm.
        result("R4.9", "15 mm; 5 mm right after a restart in a wave",
               format("%.2f mm; %.2f mm", worst, after_restart),
               worst <= 15 && after_restart <= 5 && ghost.restarts > 10);
    }
    UT_CASE("R4.9 the ghost ball follows a fast sine that is reported ten times a second") {
        Random random(1);
        const Run run = fast_sine(RIG_LIKE, 1, 2, 300, random);
        GhostBall ghost(CONFIG, RIG_LIKE);
        double sum = 0;
        int count = 0;
        for (size_t i = 0; i < run.time.size(); i += 10) {
            Status s;
            s.header = {"status", "m3", 1, rounded(1000 * run.time[i])};
            s.height = run.height[i];
            s.bottom_rpm = run.bottom_rpm[i];
            const double height = *ghost.update(s);
            if (run.time[i] >= 5) {  // the first height comes without a velocity
                sum += (height - run.height[i]) * (height - run.height[i]);
                ++count;
            }
        }
        // 34 mm when the new throttle counts for the whole time between two reports.
        const double error = std::sqrt(sum / count);
        UT_CHECKF(error < 20, "%.1f mm", error);
    }
    UT_CASE("R4.9 the ghost ball stays with the ball of the rig's recorded flights") {
        const Model model = load_model(load_config().model_file);
        double sum = 0;
        int count = 0, jumps = 0;
        for (const fs::path& log : rig_logs()) {
            BoardText board;
            GhostBall ghost(CONFIG, model);
            for (const std::string& line : lines_of(log)) {
                if (!board.read(line, 0))
                    continue;
                const int before = ghost.restarts;
                const auto height = ghost.update(board.status);
                if (!height || board.status.state != "run")
                    continue;
                sum += std::pow(*height - *board.status.height, 2);
                ++count;
                jumps += ghost.restarts - before;
            }
        }
        const double error = std::sqrt(sum / count);
        result("R4.9", "25 mm on the recorded flights, no jump",
               format("%.1f mm RMS in %d s, %d jumps", error, count / 10, jumps),
               error <= 25 && jumps == 0);
    }
    UT_CASE("R4.9 thirty heights a second when the board reports only ten times") {
        Random random(2);
        const Run run = fast_sine(RIG_LIKE, 1, 4, 200, random);
        save_model(TEMP / "rig_like.json", RIG_LIKE, "test");
        Running<ModelProgram> live(TEMP / "rig_like.json");
        GhostBall offline(CONFIG, RIG_LIKE);
        std::vector<Arrival> arrivals;
        double worst = 0;
        const auto start = Clock::now();
        for (size_t i = 0; i < 400; i += 10) {
            Status s;
            s.header = {"status", "m3", 1, rounded(1000 * run.time[i])};
            s.height = run.height[i];
            s.bottom_rpm = run.bottom_rpm[i];
            live.board.send(write_status(s), "127.0.0.1", live.program.port());
            collect(live.gateway, arrivals,
                    10 * i + 100 -
                        std::chrono::duration<double, std::milli>(Clock::now() - start).count());
            if (i == 10)
                arrivals.clear();  // two reports tell how often the board reports
            // The way of the ball in the next 70 ms.
            const double now = *offline.update(s), way = run.height[i + 7] - run.height[i];
            if (i >= 200)
                worst = std::max(worst, std::fabs(*offline.ahead(0.07) - now - way));
        }
        const Stream stream = stream_of(arrivals);
        UT_CHECKF(std::fabs(stream.rate - 30) < 0.5 && stream.largest_gap < 50,
                  "%.1f per second, largest gap %.0f ms", stream.rate, stream.largest_gap);
        UT_CHECKF(worst < 8, "%.1f mm", worst);
    }
    UT_CASE("rules of the ghost ball") {
        const Model model = SYNTHETIC_RIG;
        GhostBall ghost(CONFIG, model);
        auto update = [&](long long t, const char* state, std::optional<double> height, double rpm,
                          long long session = 1) {
            Status s;
            s.header = {"status", "m3", session, t};
            s.state = state;
            s.height = height;
            s.bottom_rpm = rpm;
            return ghost.update(s);
        };
        const double hover = model.hover_rpm;
        UT_CHECK(!update(-990, "idle", 20, 0));
        // Until the ball lifts the ghost ball lies on the grille with it, at any throttle.
        for (int i = 1; i <= 30; ++i)
            UT_CHECK(update(33 * i - 990, "launch", 20, 1.1 * hover) == 20.0);
        UT_CHECK(!update(66, "fault", 500, hover));
        UT_CHECK(update(100, "run", 500, hover) == 500.0);
        UT_CHECK(std::fabs(*update(133, "run", 590, hover) - 500) <
                 1);                                        // a gap below 100 mm is shown
        UT_CHECK(update(166, "run", 610, hover) == 610.0);  // above it the ghost ball jumps
        UT_CHECK(!update(166, "run", 610, hover) &&
                 !update(90, "run", 610, hover));            // repeated, old
        UT_CHECK(update(900, "run", 480, hover) == 480.0);   // after a silence
        UT_CHECK(update(5, "run", 450, hover, 2) == 450.0);  // the board restarted
        std::optional<double> height;
        for (int i = 1; i < 90; ++i)
            height = update(5 + 33 * i, "run", {}, model.bottom_max_rpm, 2);
        UT_CHECK(height == CONFIG.rig.ceiling);
        UT_CHECK(velocity_from_heights({{0, 500}, {33, 510}}) == 0);
        UT_CHECK(std::fabs(velocity_from_heights({{0, 500}, {33, 506.6}, {66, 513.2}}) - 200) <
                 1e-9);
    }
}

void test_ghost_correction() {
    const Model model = SYNTHETIC_RIG;
    // The real throttle that carries the ball is 1 % above the model's: the ball stands still and
    // the model alone would rise.
    const double throttle = 1.01 * model.hover_rpm;
    const double rise = model.steady_velocity(throttle);  // mm/s
    GhostBall ghost(CONFIG, model);
    long long t = 0;
    auto update = [&](const char* state, std::optional<double> height) {
        Status s;
        s.header = {"status", "m3", 1, t += 33};
        s.state = state;
        s.height = height;
        s.bottom_rpm = throttle;
        return ghost.update(s);
    };
    auto fly = [&](double seconds, std::optional<double> height) {
        double last = 0;
        for (int i = 0; i < seconds * 30; ++i)
            last = *update("run", height);
        return last;
    };
    UT_CASE("the ghost ball learns the drift of the throttle") {
        UT_CHECK(std::fabs(fly(40, 500) - 500) < 1);
        UT_CHECK(ghost.restarts == 1);
        // Without a height it goes on with what it has learned.
        UT_CHECK(std::fabs(fly(2, {}) - 500) < 2);
    }
    UT_CASE("the ghost ball does not copy a sudden move of the ball") {
        fly(20, 500);
        const double after = fly(0.3, 580);  // moved by hand, the throttle stays the same
        UT_CHECK(after > 500 && after < 520);
        fly(40, 500);
    }
    UT_CASE("a jump keeps the learned drift, a new flight forgets it") {
        ghost.ball->height += 150;
        UT_CHECK(update("run", 500) == 500.0);
        UT_CHECK(std::fabs(fly(2, {}) - 500) < 0.2 * 2 * rise);
        update("idle", 500);
        update("run", 500);
        UT_CHECK(fly(2, {}) - 500 > 0.8 * 2 * rise);
    }
}

// --- Model, files, messages, scenarios -----------------------------------------------------------

void test_model() {
    UT_CASE("plant model") {
        const Model m = SYNTHETIC_RIG;
        UT_CHECK(std::fabs(m.acceleration(m.hover_rpm, 0)) < 1e-9 &&
                 m.acceleration(0, 0) == -GRAVITY);
        for (double a : {-12000.0, -500.0, 0.0, 800.0})
            UT_CHECK(std::fabs(m.acceleration(m.required_rpm(a, 120), 120) - a) < 1e-6);
        // The same when the throttle does not act in proportion and a moving ball loses air, also
        // below the lowest throttle; without throttle there is no air.
        Model rig = m;
        rig.throttle_gain = 0.4;
        rig.moving_loss = 0.07;
        rig.check();
        UT_CHECK(rig.acceleration(0, 0) == -GRAVITY);
        UT_CHECK(std::fabs(rig.acceleration(m.hover_rpm, 0)) < 1e-9);
        for (double v : {-1500.0, -700.0, 120.0, 900.0, 1500.0})
            for (double a : {-9000.0, -500.0, 0.0, 800.0})
                UT_CHECK(std::fabs(rig.acceleration(rig.required_rpm(a, v), v) - a) < 1e-6);
        UT_CHECK(rig.loss(-700) == rig.loss(700) && rig.loss(5000) == rig.loss(1000));
        for (const Model& x : {m, rig, RIG_LIKE})
            for (double throttle : {0.4, 0.7, 0.97, 1.0, 1.03, 1.3, 2.5})
                UT_CHECK(std::fabs(x.acceleration(throttle * x.hover_rpm,
                                                  x.steady_velocity(throttle * x.hover_rpm))) <
                         1e-6);
        // The motor's effect follows the throttle with the lag: 63 % of a change after tau_bottom.
        const Ball after = advance_ball(m, {500, 0, 0, 2800}, {2900, 0}, {2900, 0}, m.tau_bottom,
                                        CONFIG.rig, 0.01);
        UT_CHECK(std::fabs(after.bottom_effect - (2900 - 100 / std::exp(1.0))) < 0.01);
        Ball coarse{500, 0, 0, 2900}, fine = coarse;
        for (int i = 0; i < 30; ++i)
            coarse = advance_ball(m, coarse, {2900, 0}, {2900, 0}, 1 / 30.0, CONFIG.rig, 0.01);
        for (int i = 0; i < 1000; ++i)
            fine = advance_ball(m, fine, {2900, 0}, {2900, 0}, 0.001, CONFIG.rig, 0.01);
        UT_CHECK(std::fabs(coarse.height - fine.height) < 0.01);
        Plant plant{m, CONFIG.rig, {20}, 0};
        for (int i = 0; i < 30; ++i)
            plant.step(m.hover_rpm * 0.8, 0, 1 / 60.0);
        UT_CHECK(plant.ball.height == 20);  // too little air: it stays on the grille
        for (int i = 0; i < 120; ++i)
            plant.step(m.hover_rpm * 1.15, 0, 1 / 60.0);
        UT_CHECK(plant.ball.height > 30);
        for (auto spoil : std::vector<void (*)(Model&)>{
                 [](Model& x) { x.hover_rpm = 0; }, [](Model& x) { x.hover_rpm = std::nan(""); },
                 [](Model& x) { x.terminal_velocity = -1; }, [](Model& x) { x.tau_bottom = 0; },
                 [](Model& x) { x.top_gain_rpm = -5; }, [](Model& x) { x.bottom_min_rpm = 3500; },
                 [](Model& x) { x.bottom_max_rpm = 2000; }, [](Model& x) { x.throttle_gain = 0; },
                 [](Model& x) { x.moving_loss = -0.1; },
                 [](Model& x) { x.assist_duty = {0, 700, 400, 1000}; },
                 [](Model& x) { x.assist_duty = {100, 400, 700, 1000}; },
                 [](Model& x) {
                     x.assist_duty = {0, 400, 700, 1200};
                 }}) {
            Model bad;
            spoil(bad);
            UT_CHECK(!error_of([&] { bad.check(); }).empty());
        }
    }
}

// --- The rig's board over USB --------------------------------------------------------------------

// What the board prints every 3 s on the ground.
std::string ground_line(const char* state, int with_ball = 60, const char* mode = "el") {
    return format(
        "KAMERA: saniyede 60 yukseklik, %d tanesinde top var, top 2.1 cm, bozuk 0 | M1: hazir | "
        "M3: %s | denge 1082.80 us | kapak oto | M1 saniyede 100 mesaj, bozuk 0 | mod %s, dugme 38 "
        "cm",
        with_ball, state, mode);
}
const char* const LIFTED = "TOP KALKTI, gaz 1104.50 us, denge 1102.00 us alindi, KAPAKLI ayari";

void test_board_text() {
    UT_CASE("what the rig's board prints becomes the contract's status") {
        BoardText board;
        const Status& s = board.status;
        UT_CHECK(board.read("M3 FIRCASIZ MOTOR, SURUM 22 SINIR. Komutlar: basla, dur", 0));
        const long long session = s.header.session;
        UT_CHECK(board.read(ground_line("fault"), 10));
        UT_CHECK(s.state == "fault" && s.fault == "power_up" && s.height == 21.0);
        UT_CHECK(board.read(ground_line("idle", 0), 3010));  // the camera does not see the ball
        UT_CHECK(s.state == "idle" && s.fault == "none" && !s.height && !s.target);
        UT_CHECK(s.header.t_ms == 3010 && board.may_be_silent());

        UT_CHECK(board.read("KALKIS: fan hizlaniyor, top 2.1 cm'de duruyor.", 4000));
        UT_CHECK(s.state == "launch" && !board.takes_targets());
        UT_CHECK(board.read("13.1,500,19,1087.04,1087.05,1085.80", 6000));
        UT_CHECK(s.state == "launch" && s.target == 500.0 && s.height == 19.0);
        UT_CHECK(!board.may_be_silent());
        UT_CHECK(board.read(LIFTED, 6010));
        UT_CHECK(s.state == "run" && board.takes_targets());
        UT_CHECK(board.read("13.2,120,23,1104.50,1104.40,1102.00\r", 6100));
        UT_CHECK(std::fabs(*s.wanted_rpm - 2090) < 1e-6 && std::fabs(s.bottom_rpm - 2088) < 1e-6 &&
                 std::fabs(s.bottom_power - 348) < 1e-6);
        // The printed time stands still or jumps now and then; the lines are 100 ms apart anyway.
        for (const char* time : {"13.3", "13.3", "13.5", "13.6"}) {
            const long long before = s.header.t_ms;
            UT_CHECK(board.read(std::string(time) + ",300,310,1100.00,1100.00,1102.00", 6200));
            UT_CHECKF(std::llabs(s.header.t_ms - before - 100) <= 1, "%lld ms",
                      s.header.t_ms - before);
        }
        UT_CHECK(!board.read("13.7,300,3101100.00,1100.00,1102.00", 6300));  // damaged on the way

        const std::pair<const char*, const char*> ends[] = {
            {"UCUS DURDU: kamera topu 0.2 saniye goremedi. M1: calisiyor", "no_height"},
            {"UCUS DURDU: M1'den ses kesildi. M1: SES YOK", "fan_state_lost"},
            {"UCUS DURDU: M1 ariza verdi. M1: ARIZA (ic kontrol)", "m1_fault"},
            {"UCUS DURDU: acil durdurma. M1: E-STOP", "estop"},
            {"UCUS DURDU: top 35 saniyede kalkmadi. M1: hazir", "launch_failed"},
            {"UCUS DURDU: top tepede kaldi", "none"},
            {"DURDU (dugme)", "none"},
            {"DURDU", "none"}};
        for (auto [line, fault] : ends) {
            const int stops = board.stops;
            const std::string state = std::string(fault) == "none" ? "idle" : "fault";
            board.read(LIFTED, 7000);
            board.read("14.0,300,310,1100.00,1100.00,1102.00", 7010);
            UT_CHECK(board.read(line, 7020) && board.stops == stops + 1);
            UT_CHECKF(s.state == state && s.fault == fault, "%s: %s", line, s.fault.c_str());
            UT_CHECK(!s.target && s.bottom_rpm == 0 && !board.takes_targets());
            board.read(ground_line(state.c_str()), 9000);
            UT_CHECK(s.state == state && s.fault == fault);  // until the next flight
        }
        UT_CHECK(s.header.session == session);
        board.read("2.0,500,20,1080.00,1080.00,1082.80", 9100);  // it has restarted
        UT_CHECK(s.header.session != session && s.header.t_ms < 2100);
    }
    UT_CASE("the target is the dashboard's only when nobody at the rig moves the ball") {
        BoardText board;
        for (const char* own : {"MOD DUGME", "OLCUM BASLADI: 80 cm, 2 dakika 12 saniye surer",
                                "KIYAS: sertlik 100", "SINUS: 35-65 cm, tur 3.00 s ile basliyor",
                                "SINIR ARANIYOR: 20-80 cm, tur 3.02 s ile basliyor"}) {
            board.read(LIFTED, 0);
            board.read("HEDEF 50 cm", 0);
            UT_CHECK(board.takes_targets() && board.target_cm == 50);
            board.read(own, 0);
            UT_CHECKF(!board.takes_targets(), "%s", own);
            board.read("MOD EL", 0);
            UT_CHECK(board.takes_targets() && board.target_cm == 0);  // it may be elsewhere now
        }
        board.read(ground_line("idle", 60, "dugme"), 0);
        board.read(LIFTED, 0);
        UT_CHECK(!board.takes_targets());
    }
}

void test_board_program() {
    UT_CASE("over USB the rig's board gets targets and Stop, and its own word is the answer") {
        const fs::path log = TEMP / "board.log", port = TEMP / "board_port";
        write_file(log, ground_line("fault") + "\n");
        write_file(port, "");
        UdpSocket gateway{"127.0.0.1", 0}, trajectory{"127.0.0.1", 0}, model{"127.0.0.1", 0};
        Config config = CONFIG;
        config.control_board_port = 0;
        config.gateway_port = gateway.port();
        config.trajectory_port = trajectory.port();
        config.model_port = model.port();
        BoardProgram program(config, log, port);
        std::atomic<bool> stop{false};
        std::thread thread([&] { program.run(stop); });

        std::ofstream board(log, std::ios::app | std::ios::binary);
        auto prints = [&](const std::string& line) {
            board << line << "\r\n" << std::flush;
        };
        int bad = 0;
        std::vector<Ack> acks;
        std::optional<Status> status;
        auto listen = [&](double ms) {
            std::vector<Arrival> arrivals;
            acks.clear();
            collect(gateway, arrivals, ms);
            for (auto& [when, datagram] : arrivals) {
                bad += problems_in(datagram);
                const Json message(datagram);
                if (read_header(message).type == "ack")
                    acks.push_back(read_ack(message));
                else
                    status = read_status(message);
            }
            return int(arrivals.size());
        };
        auto lines_typed = [&](const std::string& words) {
            const auto lines = lines_of(port);
            return std::count(lines.begin(), lines.end(), words);
        };
        auto target = [&](double height) {
            gateway.send(write_target_points(1, 0, {{0, 500, 0, 0}, {200, height, 0, 0}}),
                         "127.0.0.1", program.port());
        };
        int requests = 0;
        auto answer_to = [&](const std::string& command) {
            gateway.send(format("{\"type\":\"command\",\"src\":\"m5\",\"session\":1,\"t\":0,"
                                "\"request_id\":%d,\"cmd\":%s}",
                                ++requests, command.c_str()),
                         "127.0.0.1", program.port());
            listen(100);
            return acks.size() == 1 && acks[0].request_id == requests ? acks[0].reason
                                                                      : std::string("no answer");
        };

        UT_CHECK(listen(300) == 0);  // what it said before is not news
        prints(ground_line("idle"));
        const int repeated = listen(1200);
        UT_CHECKF(repeated == 3, "%d", repeated);  // at once and every 0.5 s
        UT_CHECK(status && status->state == "idle" && status->height == 21.0);
        std::vector<Arrival> copies;
        collect(trajectory, copies, 50);
        collect(model, copies, 50);
        UT_CHECK(copies.size() == 6);

        target(604);
        listen(100);
        UT_CHECK(read_file(port).empty());  // not before the ball flies
        prints("KALKIS: fan hizlaniyor, top 2.1 cm'de duruyor.");
        prints(LIFTED);
        prints("13.1,500,510,1100.50,1101.00,1100.00");
        listen(600);
        UT_CHECK(status->state == "run" && status->height == 510.0);
        // Without an answer it is typed three times, then only once a second.
        UT_CHECKF(lines_typed("hedef 60") == 3, "%d", int(lines_typed("hedef 60")));
        prints("HEDEF 60 cm");
        listen(1100);
        UT_CHECK(lines_typed("hedef 60") == 3);
        for (auto [height, words, confirmed] :
             {std::tuple<double, const char*, const char*>{655, "hedef 66", "HEDEF 66 cm"},
              {900, "hedef 80", "HEDEF 80 cm"},
              {100, "hedef 15", "HEDEF 15 cm"}}) {
            target(height);
            listen(60);
            prints(confirmed);
            listen(200);
            UT_CHECKF(lines_typed(words) == 1, "%s", words);
        }

        // The motor is started with the button at the rig, the gains are in the firmware.
        UT_CHECK(answer_to("\"start\"") == "unknown_command");
        UT_CHECK(answer_to("\"reset\"") == "unknown_command");
        UT_CHECK(answer_to("\"set\",\"param\":\"kp\",\"value\":10") == "read_only");
        UT_CHECK(answer_to("\"mode\",\"mode\":\"game\"") == "wrong_mode");
        UT_CHECK(answer_to("\"mode\",\"mode\":\"wave\"") == "ok");
        prints("13.2,500,510,1100.50,1101.00,1100.00");
        listen(100);
        UT_CHECK(status->mode == "wave");

        UT_CHECK(answer_to("\"stop\"") == "no answer");  // the board has not said anything yet
        UT_CHECK(lines_typed("dur") >= 1);
        prints("DURDU");
        listen(100);
        UT_CHECK(acks.size() == 1 && acks[0].accepted && acks[0].request_id == requests);
        UT_CHECK(status->state == "idle");
        const auto asked = lines_typed("dur");
        listen(300);
        UT_CHECK(lines_typed("dur") == asked);
        UT_CHECK(bad == 0);
        stop = true;
        thread.join();
        UT_CHECK(contains(read_file(port), "\nhedef 60\n\nhedef 60\n"));
        UT_CHECK(contains(error_of([&] { BoardProgram(config, log, TEMP / "no_port"); }),
                          "cannot write to"));
        UT_CHECK(!fs::exists(TEMP / "no_port"));
        UT_CHECK(
            contains(error_of([&] { BoardProgram(config, TEMP / "no.log", ""); }), "cannot read"));
    }
}

// The shared validators of the contract look at everything M4 writes.
void test_contract() {
    UT_CASE("messages and files follow the contract") {
        auto complain = [](void*, const char* problem) {
            printf("    %s\n", problem);
        };

        // Everything the two programs send, with a wave, an accepted, a refused and a repeated
        // command.
        Running<TrajectoryProgram> live(synthetic().model_file);
        for (auto& [setting, value] : Commands{{"mode", text("sine")},
                                               {"top_assist", 1000LL},
                                               {"feed_forward", 0LL},
                                               {"frequency", 9.0},
                                               {"centre", 890.0}}) {
            live.send(setting, value);
        }
        std::vector<Arrival> arrivals;
        collect(live.gateway, arrivals, 300);
        for (int repeat = 0; repeat < 2; ++repeat) {
            live.gateway.send(write_command(1, 0, 77, "frequency", 0.2), "127.0.0.1",
                              live.program.port());
        }
        live.gateway.send(write_status(Status{}), "127.0.0.1",
                          live.program.port());  // the board's status comes here too
        collect(live.gateway, arrivals, 300);
        live.finish();
        int bad = 0, acks = 0;
        for (auto& arrival : arrivals) {
            bad += problems_in(arrival.datagram);
            acks += read_header(Json(arrival.datagram)).type == "ack";
        }
        UT_CHECK(bad == 0 && arrivals.size() > 10);
        UT_CHECK(acks == 2 && live.program.accepted == 4 &&
                 live.program.refused == 2);  // answered twice, done once

        // The files: session log with every kind of message, dataset and model file. The hand's
        // fields are not in the contract, but must not break it.
        Flight flight = load_scenario(MODULE_DIR / "demo" / "3_game.toml");
        flight.hand = load_scenario(MODULE_DIR / "demo" / "5_hand.toml").hand;
        write_session(TEMP / "log.jsonl",
                      simulate(CONFIG, SYNTHETIC_RIG, SYNTHETIC_RIG, flight).session);
        uc_logcheck check;
        uc_logcheck_init(&check, 1, complain, nullptr);
        for (const std::string& line : lines_of(TEMP / "log.jsonl"))
            uc_logcheck_line(&check, line.data(), line.size());
        const std::string dataset = read_file(TEMP / "dataset.csv");
        const std::string model = read_file(synthetic().model_file);
        UT_CHECK(check.line > 5000 && check.problems == 0);
        UT_CHECK(uc_validate_dataset_text(dataset.data(), dataset.size(), complain, nullptr) == 0);
        UT_CHECK(uc_validate_model_text(model.data(), model.size(), complain, nullptr) == 0);
    }
}

void test_files() {
    UT_CASE("model file, configuration and TOML") {
        save_model(TEMP / "sub" / "m.json", SYNTHETIC_RIG, "test");
        const Model again = load_model(TEMP / "sub" / "m.json");
        for (const auto& f : MODEL_FIELDS)
            UT_CHECK(again.*f.value == SYNTHETIC_RIG.*f.value);
        load_model(MODULE_DIR / "demo" / "model_parameters.json");
        const Model rig = load_model(load_config().model_file);  // the one the programs use
        UT_CHECK(rig.throttle_gain < 1 && rig.moving_loss > 0);
        for (const char* bad :
             {"{", "[]", "{\"model\":\"other\",\"version\":1}",
              "{\"model\":\"ultrasonik-plant\",\"version\":99}",
              "{\"model\":\"ultrasonik-plant\",\"version\":1,\"coefficients\":{}}"}) {
            write_file(TEMP / "bad.json", bad);
            UT_CHECK(!error_of([] { load_model(TEMP / "bad.json"); }).empty());
        }

        const std::string good = read_file(MODULE_DIR / "config" / "m4.toml");
        const std::vector<std::array<const char*, 3>> mistakes{
            {"trajectory_port = 5006", "trajectory_port = 70000", "trajectory_port"},
            {"send_rate_hz = 30", "send_rate_hz = 0", "send_rate_hz"},
            {"point_interval_ms = 20", "point_interval_ms = 30", "multiple"},
            {"usable_min_mm = 150.0", "usable_min_mm = 2000.0", "usable_min_mm"},
            {"wave_speed_max_mm_s = 100.0", "wave_speed_max_mm_s = -1", "wave_speed_max_mm_s"},
            {"steady_share = 0.80", "steady_share = 0.95", "shares"},
            {"reset_gap_mm = 100.0", "", "reset_gap_mm"},
            {"[ghost]", "[ghost]\nextra_key = 1", "unknown keys"},
            {"camera_delay_ms = 0.0", "camera_delay_ms = -5", "camera_delay_ms"},
            {"[network]", "[network", "not valid TOML"}};
        for (auto& [old, changed, words] : mistakes) {
            std::string spoiled = good;
            spoiled.replace(spoiled.find(old), std::strlen(old), changed);
            write_file(TEMP / "bad.toml", spoiled);
            std::string error = error_of([] { load_config(TEMP / "bad.toml"); });
            UT_CHECKF(contains(error, words), "%s", error.c_str());
        }
        UT_CHECK(contains(error_of([] { load_config(TEMP / "nothing.toml"); }), "not found"));

        auto tables =
            parse_toml("a = 1_000 # one\nb = 'x # y'\r\n[[c]]\nd = true\n[[c]]\nd = -2.5e1\n");
        UT_CHECK(tables.size() == 3 && *tables[0].find("a") == Value(1000LL) &&
                 *tables[0].find("b") == text("x # y"));
        UT_CHECK(*tables[1].find("d") == Value(true) && *tables[2].find("d") == Value(-25.0));
        for (const char* bad : {"a = = 3", "a = sine", "a = \"x", "a = 1 2", "a = 1\na = 2", "= 3",
                                "[x]\n[x]", "a"}) {
            UT_CHECKF(contains(error_of([&] { parse_toml(bad); }), "not valid TOML"), "%s", bad);
        }
    }
}

void test_messages() {
    UT_CASE("messages") {
        std::vector<TargetPoint> points(11, TargetPoint{4000000000, 999.99, -2000, 3});
        const std::string message = write_target_points(4294967295, 4000000000, points);
        const auto back = read_target_points(Json(message));
        UT_CHECK(message.size() < 1200 && back.size() == 11 && back[0].height == 999.99 &&
                 back[0].feed_forward == -2000);
        const Command assist = read_command(Json(write_command(7, 5, 78, "top_assist", 500LL)));
        UT_CHECK(assist.parameter == "top_assist" && assist.value == Value(500.0) &&
                 assist.problem.empty());
        const Ack ack = read_ack(Json(write_ack(9, 21, assist, {false, 250LL, "too fast"})));
        UT_CHECK(!ack.accepted && ack.reason == "infeasible" && ack.why() == "too fast" &&
                 ack.request_id == 78);
        UT_CHECK(ack.parameter == "top_assist" && ack.applied == Value(250.0));
        UT_CHECK(
            write_model_height(1, 2, 512.64, true) ==
            R"({"type":"model_height","src":"m4","session":1,"t":2,"h_mm":512.6,"valid":true,"reset":true})");
        for (auto& [setting, value, problem] :
             std::vector<std::tuple<const char*, Value, const char*>>{
                 {"frequency", 3.0, "out_of_range"},
                 {"rise_fall_ratio", 3.0, "out_of_range"},
                 {"centre", text("high"), "not_a_number"},
                 {"kp", 3.0, "unknown_param"},
                 {"mode", text("asymmetric"), ""}}) {
            UT_CHECKF(read_command(Json(write_command(1, 0, 1, setting, value))).problem == problem,
                      "%s", setting);
        }
        UT_CHECK(
            read_command(
                Json(
                    R"({"type":"command","src":"m5","session":1,"t":0,"request_id":1,"cmd":"start"})"))
                .problem == "unknown_command");
        for (
            const char* bad :
            {"", "not json", "\xff\xfe", "[1, 2, 3]", "\"text\"", "{\"type\": \"command\"}",
             R"({"type":"command","src":"x","session":1.5,"t":0,"request_id":1,"cmd":"mode","mode":"sine"})",
             R"({"type":"command","src":"","session":1,"t":0,"request_id":1,"cmd":"mode","mode":"sine"})",
             R"({"type":"ack","src":"x","session":1,"t":0,"request_id":1,"cmd":"mode","mode":"sine"})",
             R"({"type":"command","src":"x","session":1,"t":0,"cmd":"mode","mode":"sine"})"}) {
            UT_CHECKF(!error_of([&] { read_command(Json(bad)); }).empty(), "%s", bad);
        }
    }
}

void test_scenarios() {
    UT_CASE("demo scenarios do what their comments say") {
        auto fly = [](const char* name) {
            const Flight flight = load_scenario(MODULE_DIR / "demo" / name);
            return simulate(stand_in_limits(load_config()), load_model(flight.model_file),
                            SYNTHETIC_RIG, flight);
        };
        auto refused = [](const FlightResult& flight) {
            std::string list;
            for (auto& [change, answer] : flight.answers)
                if (!answer.accepted)
                    list += format("%g %s; ", change.time, change.parameter.c_str());
            return list;
        };
        UT_CHECK(refused(fly("1_waves.toml")).empty());
        UT_CHECK(refused(fly("2_refusals.toml")) ==
                 "10 frequency; 17 centre; 24 upper_amplitude; 31 mode; 38 rise_fall_ratio; ");
        UT_CHECK(
            refused(fly("scenario_hard.toml")) ==
            "38 frequency; 45 rise_fall_ratio; 55 rise_fall_ratio; 65 centre; 114 frequency; ");
        UT_CHECK(refused(fly("scenario_game.toml")) == "36 centre; ");
        UT_CHECK(fly("4_fault.toml").statuses.back().state == "fault");
        load_scenario(MODULE_DIR / "demo" / "scenario_easy.toml");
        load_scenario(MODULE_DIR / "demo" / "scenario_blank.toml");

        const auto game = fly("3_game.toml");
        long long best = 0;
        for (const Status& s : game.statuses) {
            if (s.game_score)
                best = std::max(best, *s.game_score);
            UT_CHECK(s.target.has_value() !=
                     s.game_phase.has_value());  // no target while the player flies
        }
        UT_CHECK(best >= 3);

        const std::vector<std::pair<const char*, const char*>> mistakes{
            {"duration_s = 2", "duration_s"},
            {"speed = 3", "unknown key"},
            {"[[command]]\nmode = 'sine'", "no at_s"},
            {"[[command]]\nat_s = 99\nmode = 'sine'", "outside the flight"},
            {"[[command]]\nat_s = 3\namplitude = 50", "unknown setting 'amplitude'"},
            {"[[command]]\nat_s = 3", "no setting"},
            {"duration_s = = 3", "not valid TOML"},
            {"[[command]]\nat_s = 3\nmode = 'sine'\nfault_at_s = 10",
             "unknown setting 'fault_at_s'"},
            {"duration_s = 20\nfault_at_s = 30", "fault_at_s 30 is outside the flight"},
            {"[[hand]]\nheight = 400", "hand 1 has no at_s"},
            {"[[hand]]\nat_s = 99\nheight = 400", "outside the flight"},
            {"[[hand]]\nat_s = 3\nheigth = 400", "unknown key 'heigth'"},
            {"[[hand]]\nat_s = 3\nheight = 1200", "between 0 and 1000 mm"},
            {"[[hand]]\nat_s = 9\nheight = 400\n[[hand]]\nat_s = 9", "order of their times"}};
        for (auto& [file, words] : mistakes) {
            write_file(TEMP / "scenario.toml", file);
            std::string error = error_of([] { load_scenario(TEMP / "scenario.toml"); });
            UT_CHECKF(contains(error, words), "%s", error.c_str());
        }
    }
    UT_CASE("zone game and session file") {
        Random random(1);
        ZoneGame game;
        UT_CHECK(game.strip(0) == 100 && game.strip(6) == 900);
        game.start(0, random);
        const int first = game.zone;
        for (int i = 0; i < 390; ++i)
            game.step(i / 60.0, 1 / 60.0, game.zone == first ? game.zone_centre() : 0, random);
        UT_CHECK(game.phase == "playing" && game.score == 1 && game.zone != first);
        for (int i = 390; i < 64 * 60; ++i)
            game.step(i / 60.0, 1 / 60.0, 0, random);
        UT_CHECK(game.phase == "over");

        const auto flight = simulate(CONFIG, SYNTHETIC_RIG, SYNTHETIC_RIG, wave_flight(5));
        write_session(TEMP / "session.jsonl", flight.session);
        RigData read;
        for (const std::string& line : lines_of(TEMP / "session.jsonl"))
            read.add_log_line(line);
        UT_CHECK(read.used == int(flight.session.size()) && read.unusable == 0);
    }
}

// --- Hand tracking -------------------------------------------------------------------------------
// M2 measures the hand and sends targets; M4 flies the ball there and the twin shows the hand.

void test_hand_tracking() {
    UT_CASE("the simulated hand sends its heights as M2 does") {
        HandFollower follower;
        std::vector<std::pair<double, double>> sent;  // time, height
        for (int i = 0; i < 60 * 12; ++i) {
            const double t = i / 60.0;
            std::optional<double> hand;
            if (t < 2)
                hand = 400;
            else if (t < 6)
                hand = 400 + 200 * (t - 2);  // up to 1200 mm, far above the tube
            else if (t >= 9)
                hand = 20;
            if (auto height = follower.step(t, hand))
                sent.push_back({t, *height});
        }
        UT_CHECK(std::fabs(sent.front().first - 14 / 60.0) < 1e-9 && sent.front().second == 400);
        double closest = 1e9, lowest = 1e9, highest = 0;
        for (size_t i = 0; i < sent.size(); ++i) {
            if (i)
                closest = std::min(closest, sent[i].first - sent[i - 1].first);
            lowest = std::min(lowest, sent[i].second);
            highest = std::max(highest, sent[i].second);
            UT_CHECK(sent[i].first < 6 || sent[i].first >= 9);  // without a hand nothing is sent
        }
        UT_CHECK(closest >= HandFollower::EVERY_S - 1e-9 && lowest == 100 && highest == 900);
        UT_CHECK(!hand_at({}, 1) && !hand_at({{2, 300.0}}, 1) && *hand_at({{2, 300.0}}, 3) == 300);
        UT_CHECK(std::fabs(*hand_at({{2, 300.0}, {4, 500.0}}, 3) - 400) < 1e-9 &&
                 !hand_at({{2, 300.0}, {4, {}}}, 5));
    }
    UT_CASE("the ball goes to the hand and stays when it is taken away") {
        const Flight flight = load_scenario(MODULE_DIR / "demo" / "5_hand.toml");
        const Config config = stand_in_limits(load_config());
        const FlightResult flown =
            simulate(config, load_model(flight.model_file), SYNTHETIC_RIG, flight);
        const auto behind = flown.behind_hand();
        UT_CHECK(behind && flown.hand_refusals.empty() && flown.hand_commands > 100);
        result("Hand", "the ball follows the hand at most 1 s later, at most 25 mm beside its way",
               format("%.2f s later, %.1f mm RMS, %d commands, none refused", behind->first,
                      behind->second, flown.hand_commands),
               behind->first <= 1 && behind->second <= 25);

        // From 28 to 34 s there is no hand; the last height was 480 mm.
        double farthest = 0;
        for (const Frame& f : flown.frames) {
            if (f.time < 30 || f.time > 33.9)
                continue;
            UT_CHECK(!f.hand && std::fabs(f.target - 480) < 6);
            farthest = std::max(farthest, std::fabs(f.height - 480));
        }
        result("Hand", "without a hand the ball stays within 20 mm of its last height",
               format("at most %.1f mm away", farthest), farthest <= 20);

        // The rig's own limits hold for the hand too: above 800 mm M4 refuses.
        Flight high = flight;
        high.hand = {{3, 780.0}, {6, 780.0}, {8, 880.0}, {12, 880.0}};
        high.duration_s = 12;
        const FlightResult refused =
            simulate(load_config(), load_model(flight.model_file), SYNTHETIC_RIG, high);
        UT_CHECK(!refused.hand_refusals.empty());
        for (const Frame& f : refused.frames)
            UT_CHECK(f.target <= 800);
    }
}

void test_twin_hand() {
    UT_CASE("the twin shows the hand that M2 sees") {
        const Flight flight = load_scenario(MODULE_DIR / "demo" / "5_hand.toml");
        const FlightResult flown =
            simulate(stand_in_limits(load_config()), SYNTHETIC_RIG, SYNTHETIC_RIG, flight);
        RigData data;
        for (const SessionLine& line : flown.session)
            data.add(double(line.received_ms), Json(line.message));
        UT_CHECK(data.unusable == 0);
        double worst = 0;
        for (const Frame& f : flown.frames) {
            const auto shown = data.heights_at(f.time * 1000 + 2).hand;
            if (f.hand && shown)
                worst = std::max(worst, std::fabs(*shown - *f.hand));
        }
        result("Hand", "the twin shows the hand within 1 mm of the measured height",
               format("%.2f mm", worst), worst <= 1);

        View view = data.at(12000, true);
        UT_CHECK(view.hand_mode && view.hand && view.hand_cover == 1 && view.hand_note.empty());
        UT_CHECK(data.at(5050, true).hand_cover < 0.5 && data.at(5300, true).hand_cover == 1);
        view = data.at(28200, true);  // it fades where it was seen last
        UT_CHECK(view.hand && std::fabs(*view.hand - 480) < 3 && view.hand_cover > 0 &&
                 view.hand_cover < 1 && !data.heights_at(28200).hand);
        view = data.at(30000, true);
        UT_CHECK(view.hand_mode && !view.hand && view.hand_cover == 0 &&
                 view.hand_note == "no hand" && view.ball);

        // More than a hundred heights of the hand are a few movements, not a hundred commands.
        int commands = 0, movements = 0;
        for (const CommandLine& c : view.commands) {
            ++commands;
            movements += !c.goes_on;
        }
        UT_CHECKF(commands == flown.hand_commands && movements < 10, "%d of %d", movements,
                  commands);
    }
    UT_CASE("a hand that cannot be read does no harm") {
        RigData data;
        auto height = [&](double rx, const HandReading& hand) {
            return data.add(rx, Json(write_height(1, 0, 500, 0, 0, 60, hand)));
        };
        height(1000, {});
        UT_CHECK(!data.at(1000, false).hand_mode && !data.at(1000, false).hand);
        height(1010, {true, 640.0, ""});
        height(1020, {true, 650.0, ""});
        View view = data.at(1015, false);
        UT_CHECK(view.hand_mode && view.hand == 645.0);
        height(1030, {true, {}, "too thick: hold the hand flat, palm down"});
        view = data.at(1035, false);  // missed in one picture: the number stays
        UT_CHECK(view.hand == 650.0 && view.hand_note.empty());
        height(1125, {true, {}, "too thick: hold the hand flat, palm down"});
        UT_CHECK(data.at(1130, false).hand_note == "too thick: hold the hand flat, palm down");
        height(1140, {});  // hand mode was switched off
        UT_CHECK(!data.at(1145, false).hand_mode && !data.at(1400, false).hand);
        for (const char* odd : {"\"hand_valid\":true,\"hand_mm\":null", "\"hand_valid\":3",
                                "\"hand_valid\":true,\"hand_mm\":\"high\""}) {
            std::string message = write_height(1, 0, 512, 0, 0, 60);
            message.insert(message.size() - 1, std::string(",") + odd);
            UT_CHECKF(data.add(1150, Json(message)), "%s", odd);
        }
        view = data.at(1150, false);
        UT_CHECK(view.ball == 512.0 && !view.hand_mode && data.unusable == 0);

        // M2 and M5 both number their commands from 1; the gateway shows only M4's answers to M2.
        data = {};
        data.add(2000, Json(write_command(1, 0, 3, "frequency", 0.1)));
        auto answer = [](long long id, const char* setting, double value) {
            return write_ack(1, 0, read_command(Json(write_command(2, 0, id, setting, value))),
                             {true, value, ""});
        };
        data.add(2005, Json(answer(3, "frequency", 0.1)));
        data.add(2100, Json(answer(3, "centre", 520)));
        data.add(2200, Json(answer(4, "centre", 540)));
        data.add(2205, Json(answer(4, "centre", 540)));  // the same answer once more
        view = data.at(2300, false);
        UT_CHECK(view.commands.size() == 3 && view.commands[0].text == "frequency = 0.1" &&
                 view.commands[1].text == "centre = 520" && !view.commands[1].goes_on &&
                 view.commands[2].goes_on);

        // `param` is optional in an answer: without it the number tells which command it is.
        data.add(2400, Json(write_command(1, 0, 9, "frequency", 0.3)));
        std::string unnamed = write_ack(
            1, 0, read_command(Json(write_command(1, 0, 9, "frequency", 0.3))), {true, 0.3, ""});
        const std::string param = "\"param\":\"freq_hz\",";
        UT_CHECK(contains(unnamed, param));
        unnamed.erase(unnamed.find(param), param.size());
        data.add(2405, Json(unnamed));
        view = data.at(2410, false);
        UT_CHECK(view.commands.size() == 4 && view.commands[3].text == "frequency = 0.3" &&
                 view.commands[3].state == CommandLine::ACCEPTED);
    }
    UT_CASE("the drawn hand is where M2 measures it, and clear of the rig") {
        std::vector<Vertex> space(60000);
        HandShape hand;
        hand.make(space.data(), int(space.size()), 3);
        UT_CHECK(hand.skin() > 10000 && hand.skin() % 3 == 0 && hand.all() < int(space.size()));

        const Sheet sheet = load_sheet();
        const double tube = sheet.at("tube.outer_diameter") / 2;
        const double front = sheet.at("column.depth") / 2 + 4;  // of the LEDs on the board
        const double right = sheet.at("column.distance_beside_axis") + sheet.at("column.width");
        double skin_error = 0, from_tube = 1e9, from_board = 1e9;
        // M2 takes the 60 mm nearest to the tube and, in every column of its picture, the middle
        // between the lower and the upper edge.
        std::vector<std::pair<double, double>> edges(60, {1e9, -1e9});
        for (int i = 0; i < hand.all(); ++i) {
            const Vec p = space[i].place;
            if (i < hand.skin() && HandShape::in_hand(p).x < HandShape::SLEEVE)
                skin_error = std::max(
                    skin_error, std::fabs(double(HandShape::distance(HandShape::in_hand(p)))));
            from_tube = std::min(from_tube, std::hypot(p.x, p.z) - tube);
            if (p.x < right)
                from_board = std::min(from_board, p.z - front);
            const int column = int(p.x - HandShape::TIP.x + 1);
            if (column >= 0 && column < 60) {
                edges[column].first = std::min(edges[column].first, double(p.y));
                edges[column].second = std::max(edges[column].second, double(p.y));
            }
        }
        std::vector<double> middles;
        for (auto& [low, high] : edges)
            if (low < high)
                middles.push_back((low + high) / 2);
        std::sort(middles.begin(), middles.end());
        const double middle = middles[middles.size() / 2];
        result("Hand", "the fingers' middle is drawn within 3 mm of the measured height",
               format("%.1f mm; %.0f mm beside the tube, %.0f mm in front of the board", middle,
                      from_tube, from_board),
               std::fabs(middle) <= 3 && from_tube > 10 && from_board > 2);
        UT_CHECKF(skin_error < 0.5, "%g", skin_error);

        // The shadow's place is written into the text of the GPU program.
        const std::string shader = SHADING;
        UT_CHECK(contains(shader, format("vec2(%.1f, %.1f)", double(HandShape::TIP.x),
                                         double(HandShape::TIP.z))) &&
                 contains(shader, format("%.4f", std::cos(double(HandShape::TURNED)))) &&
                 contains(shader, format("%.4f", std::sin(double(HandShape::TURNED)))));
    }
}

// --- R4.10 to R4.12: the 3D twin -----------------------------------------------------------------

void test_rig_parts() {
    UT_CASE("R4.10 the twin's scene matches the dimension sheet") {
        Sheet sheet = load_sheet();
        std::map<std::string, std::vector<Part>> parts;
        for (const Part& part : build_rig(sheet))
            parts[part.name].push_back(part);
        auto one = [&](const char* name) {
            return parts.at(name)[0];
        };
        auto top = [](const Part& p) {
            return p.centre.y + p.size.y / 2;
        };
        auto bottom = [](const Part& p) {
            return p.centre.y - p.size.y / 2;
        };
        auto left = [](const Part& p) {
            return p.centre.x - p.size.x / 2;
        };
        const auto &marks = parts["mark"], &leds = parts["led"], &strips = parts["strip"];

        // Every size of the sheet, measured on the parts that are drawn.
        const Sheet measured{
            {"tube.length", one("tube-outer").size.y},
            {"tube.outer_diameter", one("tube-outer").size.x},
            {"tube.inner_diameter", one("tube-inner").size.x},
            {"ball.diameter", one("ball").size.x},
            {"marks.spacing", marks[1].centre.y - marks[0].centre.y},
            {"marks.count", double(marks.size())},
            {"marks.band_height", marks[0].size.y},
            {"bottom_grille.thickness", one("bottom-grille").size.y},
            {"top_grille.thickness", one("top-grille").size.y},
            {"straightener.length", one("straightener").size.y},
            {"plenum.width", one("plenum").size.x},
            {"plenum.depth", one("plenum").size.z},
            {"plenum.height", one("plenum").size.y},
            {"bottom_blower.diameter", one("bottom-blower").size.x},
            {"bottom_blower.width", one("bottom-blower").size.y},
            {"base.width", one("base").size.x},
            {"base.depth", one("base").size.z},
            {"base.thickness", one("base").size.y},
            {"frame.rod_diameter", one("rod").size.x},
            {"frame.rod_distance", parts["rod"].back().centre.x},
            {"frame.collar_diameter", one("collar").size.x},
            {"frame.collar_height", one("collar").size.y},
            {"column.width", one("board").size.x},
            {"column.depth", one("board").size.z},
            {"column.height", one("board").size.y},
            {"column.distance_beside_axis", left(one("board"))},
            {"led.strips", double(strips.size())},
            {"led.strip_leds", double(leds.size()) / strips.size()},
            {"led.pitch", leds[1].centre.x - leds[0].centre.x},
            {"led.size", leds[0].size.x},
            {"led.first_distance", leds[0].centre.x},
            {"led.lowest_strip_height", strips.front().centre.y},
            {"led.highest_strip_height", strips.back().centre.y}};
        double worst = measured.size() == sheet.size() ? 0 : 1e9;
        for (auto& [name, value] : sheet) {
            worst =
                std::max(worst, measured.count(name) ? std::fabs(measured.at(name) - value) : 1e9);
        }
        result("R4.10", "every size within 1 mm of the sheet",
               format("%d sizes, largest difference %.4f mm", int(sheet.size()), worst),
               worst <= 1);

        UT_CHECK(top(one("bottom-grille")) == 0 && bottom(one("tube-outer")) == 0 &&
                 bottom(one("top-grille")) == top(one("tube-outer")));
        UT_CHECK(left(one("board")) >= one("plenum").size.x / 2 &&
                 bottom(one("board")) == top(one("base")));
        UT_CHECK(CONFIG.rig.floor == one("ball").size.y / 2 &&
                 CONFIG.rig.ceiling == sheet["tube.length"] - one("ball").size.y / 2);
        UT_CHECK(ZoneGame().low == strips.front().centre.y &&
                 ZoneGame().high == strips.back().centre.y);
        sheet.erase("tube.length");
        UT_CHECK(contains(error_of([&] { build_rig(sheet); }), "tube.length is missing"));
    }
}

void test_twin_data() {
    UT_CASE("the twin shows what was measured, and nothing else") {
        RigData data;
        auto add = [&](double rx, const std::string& message) {
            return data.add(rx, Json(message));
        };
        auto height = [](double mm) {
            return write_height(1, 0, mm, 0, 0, 60);
        };
        UT_CHECK(data.at(0, true).banner() == "No data");
        add(1000, height(400));
        add(1040, height(440));
        add(1300, height(500));
        add(1020, height(410));  // arrived out of order
        UT_CHECK(std::fabs(*data.at(1010, true).ball - 405) <
                 1e-9);                               // on the line between two samples
        UT_CHECK(data.at(1200, true).ball == 440.0);  // a long gap: the last one is held
        UT_CHECK(data.at(4200, true).ball == 500.0 && data.at(4301, true).banner() == "No data" &&
                 !data.at(999, true).ball);

        Status status;
        status.header = {"status", "m3", 1, 0};
        status.height = 480;
        status.target = 500;
        status.bottom_rpm = 2840;
        add(2000, write_status(status));
        add(2000, write_model_height(1, 0, 470, false));
        View view = data.at(2010, false);
        UT_CHECK(view.ghost == 470.0 && view.banner().empty() && view.title() == "Hold, running" &&
                 view.task().empty());
        UT_CHECK(!data.at(2600, false).ghost);  // an old prediction is not shown
        status.state = "fault";
        status.fault = "no_height";
        add(2100, write_status(status));
        UT_CHECK(data.at(2110, false).banner() == "Fault: no_height" &&
                 !data.at(2110, false).ghost);

        status.state = "run";
        status.fault = "none";
        status.mode = "game";
        status.target.reset();
        add(2150, write_status(status));  // a game status without its phase is still a status
        UT_CHECK(data.unusable == 0 && data.at(2150, true).game());
        status.game_phase = "playing";
        status.game_score = 2;
        status.game_zone = 3;
        status.game_in_zone = false;
        add(2200, write_status(status));
        view = data.at(2210, false);
        UT_CHECK(view.task() == "Move the ball to zone 4");
        UT_CHECK(view.strip_colour(3) == 0x00d04a && view.strip_colour(4) == 0x00d04a &&
                 view.strip_colour(2) != 0x00d04a);

        for (int i = 0; i < 9; ++i)
            add(3000 + 100 * i, write_command(1, 0, i, "frequency", 0.1 * i));
        add(3405, write_ack(1, 0, read_command(Json(write_command(1, 0, 4, "frequency", 0.4))),
                            {false, 0.1, "too fast"}));
        view = data.at(3410, true);
        UT_CHECK(view.commands.size() == 9 && view.commands[4].text == "frequency = 0.4" &&
                 view.commands[4].reason == "too fast");
        UT_CHECK(view.commands[4].state == CommandLine::REFUSED &&
                 view.commands[3].state == CommandLine::SENT &&
                 view.commands[5].state == CommandLine::UPCOMING);
        UT_CHECK(data.at(3402, true).commands[4].state ==
                 CommandLine::SENT);  // the answer had not arrived yet

        // What a browser gets from the gateway: several messages in one frame, and answers without
        // their command.
        const std::string ack = write_ack(
            1, 0, read_command(Json(write_command(1, 0, 90, "centre", 620.0))), {true, 620.0, ""});
        UT_CHECK(data.add_frame("{\"ws\":\"data\",\"items\":[{\"rx\":4000,\"msg\":" + height(610) +
                                "},{\"rx\":4010,\"msg\":" + height(620) + "}]}"));
        UT_CHECK(data.add_frame("{\"ws\":\"event\",\"rx\":4012,\"msg\":" + ack + "}") &&
                 !data.add_frame("{\"ws\":\"control\"}"));
        view = data.at(4012, false);
        UT_CHECK(view.ball == 620.0 && view.commands.back().text == "centre = 620" &&
                 view.commands.back().state == CommandLine::ACCEPTED);

        UT_CHECK(!data.add_log_line("not json") && !add(4020, "{\"type\":\"height\"}") &&
                 data.unusable == 2);
        add(50, height(300));  // the gateway's clock began again: the old data are forgotten
        UT_CHECK(data.restarts == 1 && data.at(60, false).ball == 300.0 &&
                 data.at(60, false).commands.empty());

        GatewayClock clock;
        clock.arrived(1000, 5030);
        clock.arrived(1100, 5110);
        clock.arrived(1200, 5250);  // delays of 30, 10 and 50 ms
        UT_CHECK(clock.now(5300) == 1290);

        RigData sample;
        for (const std::string& line :
             lines_of(MODULE_DIR / "demo" / "sessions" / "sample_with_fault.jsonl")) {
            sample.add_log_line(line);
        }
        UT_CHECK(sample.used > 2000 && sample.unusable == 0 &&
                 sample.at(23000, true).banner() == "Fault: m1_fault");
    }
}

// Plays the gateway: accepts one viewer, answers like a WebSocket and counts what the viewer sends.
class FakeGateway {
public:
    explicit FakeGateway(int port) : listener_(tcp_listen(port)) {}
    ~FakeGateway() {
        if (viewer_ >= 0)
            tcp_close(viewer_);
        tcp_close(listener_);
    }
    bool accept() {
        std::string request;
        viewer_ = tcp_accept(listener_, 3000);
        while (viewer_ >= 0 && !contains(request, "\r\n\r\n") && tcp_wait(viewer_, 1000))
            request += tcp_read(viewer_);
        if (request.rfind("GET /ws HTTP/1.1\r\n", 0) != 0)
            return false;
        tcp_write(viewer_,
                  "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: "
                  "Upgrade\r\n\r\n");
        return true;
    }
    void send(const std::string& message) {
        std::string head = message.size() < 126
                               ? std::string{char(0x81), char(message.size())}
                               : std::string{char(0x81), 126, char(message.size() >> 8),
                                             char(message.size() & 255)};
        tcp_write(viewer_, head + message);
    }
    size_t received() { return tcp_wait(viewer_, 0) ? tcp_read(viewer_).size() : 0; }

private:
    long long listener_, viewer_ = -1;
};

void test_live_link() {
    UT_CASE("R4.12 the twin only listens, shows every state and connects again") {
        UT_CHECK(!error_of([] { LiveLink("http://x"); }).empty());
        constexpr int PORT = 58231;
        auto seconds = [](Clock::time_point since) {
            return std::chrono::duration<double>(Clock::now() - since).count();
        };
        auto gateway = std::make_unique<FakeGateway>(PORT);
        LiveLink link("ws://127.0.0.1:" + std::to_string(PORT) + "/ws");
        UT_CHECK(gateway->accept());
        RigData data;
        size_t sent_by_twin = 0;
        const std::string padding(300,
                                  ' ');  // a message longer than 125 bytes has another frame head
        for (int i = 0; i < 60; ++i) {
            gateway->send(format("{\"ws\":\"data\",\"items\":[{\"rx\":%d,\"msg\":", i * 33) +
                          write_height(1, 0, 500 + i, 0, i, 60) + "}]}" + (i % 2 ? padding : ""));
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            for (auto& message : link.take())
                data.add_frame(message);
            sent_by_twin += gateway->received();
        }
        UT_CHECK(link.connected() && data.used == 60 && data.at(59 * 33, false).ball == 559.0);

        gateway.reset();  // the gateway goes away for two seconds
        auto gone = Clock::now();
        while (link.connected() && seconds(gone) < 2)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        UT_CHECK(!link.connected());
        std::this_thread::sleep_for(std::chrono::milliseconds(2000));
        gateway = std::make_unique<FakeGateway>(PORT);
        const auto back = Clock::now();
        UT_CHECK(gateway->accept());
        const double waited = seconds(back);
        result("R4.12",
               "nothing sent to the gateway; connected again within 3 s; no data, fault and replay "
               "are shown",
               format("%d messages received, %d bytes sent; connected again after %.1f s",
                      data.used, int(sent_by_twin), waited),
               sent_by_twin == 0 && waited <= 3);
    }
}

// --- The phone app -------------------------------------------------------------------------------

void test_remote() {
    const std::string TAKE = R"({"ws":"control","action":"take"})";
    const std::string RELEASE = R"({"ws":"control","action":"release"})";
    const std::string HELLO =
        R"({"ws":"hello","client":7,"controller":null,"params":{"centre_mm":420}})";
    const std::string MINE = R"({"ws":"control","controller":7})";
    auto told = [](int request, const std::string& state, double applied, const std::string& reason,
                   int client = 7) {
        return format(R"({"ws":"cmd_state","client_req":%d,"client":%d,"param":"centre_mm",)"
                      R"("state":"%s","applied":%g,"reason":"%s"})",
                      request, client, state.c_str(), applied, reason.c_str());
    };
    auto flying = [](const std::string& mode, double target) {
        View view;
        view.no_data = false;
        view.status = Status{};
        view.status->mode = mode;
        view.status->target = target;
        return view;
    };
    using Frames = std::vector<std::string>;

    UT_CASE("the app steers only after the gateway gave it control") {
        Remote remote;
        remote.receive(HELLO);
        UT_CHECK(remote.wanted() == 420 && !remote.steers());
        remote.steer(true, flying("hold", 420));
        UT_CHECK(remote.take() == Frames{TAKE} && !remote.steers());
        remote.receive(MINE);
        UT_CHECK(remote.steers());
        UT_CHECK(remote.take().empty());  // already in hold: no mode change
        remote.move_to(5000);             // above the contract's range
        UT_CHECK(
            remote.take() ==
            Frames{R"({"ws":"cmd","client_req":1,"cmd":"set","param":"centre_mm","value":900})"});
        remote.steer(false, flying("hold", 900));
        UT_CHECK(remote.take() == Frames{RELEASE} && !remote.steers());
    }
    UT_CASE("the app ends a wave at the height of this moment, and leaves a game alone") {
        Remote remote;
        remote.receive(HELLO);
        remote.steer(true, flying("wave", 612.4));
        remote.receive(MINE);
        const Frames sent = remote.take();
        UT_CHECK(sent.size() == 3 && contains(sent[1], "\"cmd\":\"mode\",\"mode\":\"hold\"") &&
                 contains(sent[2], "\"centre_mm\",\"value\":612"));
        // A flying board keeps its mode; M4 holds all the same, so that is no reason for a note.
        remote.receive(R"({"ws":"cmd_state","client_req":1,"client":7,"cmd":"mode","mode":"hold",)"
                       R"("state":"refused","reason":"wrong_state"})");
        UT_CHECK(remote.steers() && remote.note().empty());
        Remote player;
        player.receive(HELLO);
        player.steer(true, flying("game", 300));
        UT_CHECK(player.take().empty() && !player.note().empty());
    }
    UT_CASE("the slider starts at the ball's target when the gateway does not know the height") {
        Remote remote;
        remote.receive(R"({"ws":"hello","client":7,"controller":null,"params":{}})");
        remote.steer(true, flying("hold", 314));
        remote.receive(MINE);
        UT_CHECK(remote.wanted() == 314 && remote.take().size() == 1);  // take, no mode change
    }
    UT_CASE("the slider goes back after a refusal, but not for an answer to an older move") {
        Remote remote;
        remote.receive(HELLO);
        remote.steer(true, flying("hold", 420));
        remote.receive(MINE);
        remote.move_to(600);  // request 1
        remote.move_to(850);  // request 2
        remote.receive(told(1, "confirmed", 600, "ok"));
        UT_CHECK(remote.wanted() == 850);
        remote.receive(told(2, "refused", 600, "infeasible"));
        UT_CHECK(remote.wanted() == 600 && !remote.note().empty());
        remote.receive(told(9, "confirmed", 300, "ok", 4));  // somebody else's
        UT_CHECK(remote.wanted() == 300);
    }
    UT_CASE("the app loses control with the connection or to the gateway") {
        Remote remote;
        remote.receive(HELLO);
        remote.steer(true, flying("hold", 420));
        remote.receive(MINE);
        remote.receive(R"({"ws":"control","controller":null})");
        UT_CHECK(!remote.steers() && !remote.note().empty());
        remote.steer(true, flying("hold", 420));
        remote.receive(MINE);
        remote.lost();
        UT_CHECK(!remote.steers());
    }
    UT_CASE("Stop works without the switch, and says when it was not accepted") {
        Remote remote;
        remote.receive(HELLO);
        remote.press("stop");
        UT_CHECK(remote.take() ==
                 (Frames{TAKE, R"({"ws":"cmd","client_req":1,"cmd":"stop"})", RELEASE}));
        remote.receive(MINE);
        UT_CHECK(!remote.steers() && remote.take().empty());
        remote.receive(R"({"ws":"error","reason":"control_held","controller":3})");
        remote.receive(R"({"ws":"error","reason":"not_controller"})");
        UT_CHECK(contains(remote.note(), "Not done"));
    }
    UT_CASE("the app's connection sends, and ends when the app sleeps") {
        constexpr int PORT = 58232;
        FakeGateway gateway(PORT);
        ControlLink link("ws://127.0.0.1:" + std::to_string(PORT) + "/ws");
        link.send("too early");  // not connected: dropped
        UT_CHECK(gateway.accept());
        for (int i = 0; i < 100 && !link.connected(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        link.take();
        link.send(TAKE);
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        UT_CHECK(gateway.received() == TAKE.size() + 6);
        std::this_thread::sleep_for(std::chrono::milliseconds(5500));
        UT_CHECK(!link.connected());
    }
}

void test_drawing_speed() {
    const char* twin = std::getenv("M4_TWIN");
    const std::string limit = "95th percentile of the frame time 40 ms; fewer than 50 draw calls";
    if (!twin)
        return;
    UT_CASE("R4.11 the twin draws smoothly") {
        write_session(TEMP / "wave.jsonl",
                      simulate(CONFIG, SYNTHETIC_RIG, SYNTHETIC_RIG, wave_flight(30)).session);
        const std::string answer =
            output_of("\"" + std::string(twin) + "\" \"" + (TEMP / "wave.jsonl").u8string() +
                      "\" --check " + (LONG ? "300" : "10"));
        int pictures = 0, calls = 0;
        double p95 = 0;
        if (std::sscanf(answer.c_str(), "%d pictures, 95th percentile %lf ms, %d draw calls",
                        &pictures, &p95, &calls) == 3) {
            result("R4.11", limit, answer.substr(0, answer.find('\n')), p95 <= 40 && calls < 50);
        } else {  // no screen or no graphics driver: not a failure of the twin
            printf("    R4.11: UNDECIDED, no window on this computer\n");
            report_rows += "| R4.11 | " + limit + " | no window on this computer | UNDECIDED |\n";
        }
    }
}

}  // namespace

int main(int count, char** values) {
    fs::create_directories(TEMP);
    log_info = false;
    test_python_reference(count > 1 ? fs::path(values[1])
                                    : MODULE_DIR / "fixtures" / "python_reference.jsonl");
    if (count > 1)
        return ut_summary("m4 reference");
    test_model();
    test_files();
    test_messages();
    test_board_text();
    test_board_program();
    test_contract();
    test_scenarios();
    test_hand_tracking();
    test_formulas();
    test_setting_changes();
    test_dragged_centre();
    test_whipped_centre();
    test_hard_hand();
    test_change_delay();
    test_refusals();
    test_rig_limits();
    test_target_stream();
    test_board_address();
    test_fit();
    test_rig_log();
    test_feed_forward();
    test_missing_model_file();
    test_ghost_ball();
    test_ghost_correction();
    test_rig_parts();
    test_twin_data();
    test_twin_hand();
    test_live_link();
    test_remote();
    test_drawing_speed();
    int failed = ut_summary("m4");
    write_report();
    return failed;
}
