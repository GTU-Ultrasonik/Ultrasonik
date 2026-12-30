#include "simulation.hpp"

#include "programs.hpp"
#include "uc_files.h"
#include "uc_tables.h"

#include <deque>
#include <sstream>

namespace m4 {

// Box-Muller; std::normal_distribution differs between compilers
double Random::normal(double deviation) {
    double u = (engine_() + 1.0) / 4294967297.0, v = engine_() / 4294967296.0;
    return deviation * std::sqrt(-2 * std::log(u)) * std::cos(2 * std::acos(-1.0) * v);
}

// --- Zone game -----------------------------------------------------------------------------------

void ZoneGame::start(double t, Random& random) {
    phase = "countdown";
    since_ = t;
    held_ = 0;
    score = 0;
    in_zone = false;
    zone = random.below(ZONES);
}

void ZoneGame::step(double t, double dt, double height, Random& random) {
    if (phase == "countdown" && t - since_ >= 3) {
        phase = "playing";
        since_ = t;
    }
    if (phase == "playing" && t - since_ >= 60)
        phase = "over";
    if (phase != "playing") {
        in_zone = false;
        held_ = 0;
        return;
    }
    double margin = in_zone ? 5 : 0;  // leaving a zone needs 5 mm more than entering it
    in_zone = strip(zone) - margin <= height && height <= strip(zone + 1) + margin;
    held_ = in_zone ? held_ + dt : 0;
    if (held_ >= 3) {
        ++score;
        held_ = 0;
        in_zone = false;
        zone = (zone + 1 + random.below(ZONES - 1)) % ZONES;
    }
}

namespace {

// A person on the potentiometer: sees the ball 0.3 s late, turns at a limited speed, shakes.
struct Player {
    double hover;  // knob position that holds the ball (per mille of the highest speed)
    double knob = 0, integral = 0;
    std::deque<std::pair<double, double>> seen{};  // time, height

    double turn(double t, double dt, double height, double goal, Random& random) {
        const double reaction = 0.3, step = 1500 * dt;
        seen.push_back({t, height});
        while (seen.size() > 2 && seen[1].first <= t - reaction - 0.1)
            seen.pop_front();
        auto late = seen.front(), early = seen.front();
        for (auto& s : seen)
            if (s.first <= t - reaction)
                late = s;
        double velocity = late.first > early.first
                              ? (late.second - early.second) / (late.first - early.first)
                              : 0;
        double error = goal - late.second;
        integral = std::clamp(integral + 0.02 * error * dt, -80.0, 80.0);
        double wanted = hover + 0.3 * error - 0.12 * velocity + integral + random.normal(4);
        return knob = std::clamp(knob + std::clamp(wanted - knob, -step, step), 0.0, 1000.0);
    }
};

}  // namespace

// --- Hand tracking -------------------------------------------------------------------------------

std::optional<double> HandFollower::step(double t, const std::optional<double>& hand) {
    constexpr double SMOOTH_S = 0.15, DEADBAND = 5, LOST_S = 0.1, JUMP = 60;
    if (!hand) {
        if (t - last_t_ > LOST_S)
            seen_ = 0;  // nothing is sent, so the ball stays where it is
        return {};
    }
    if (std::fabs(*hand - last_hand_) > JUMP)
        seen_ = 0;  // too fast for a hand: it is taken as another one
    last_hand_ = *hand;
    smooth_ =
        seen_ ? smooth_ + (*hand - smooth_) * (1 - std::exp(-(t - last_t_) / SMOOTH_S)) : *hand;
    ++seen_;
    last_t_ = t;
    if (seen_ < SEEN_FRAMES)
        return {};
    const double target = std::clamp(smooth_, LOWEST, HIGHEST);
    const bool changed = !sent_ || std::fabs(target - *sent_) >= DEADBAND;
    if (sent_ && t - sent_t_ < (changed ? EVERY_S : AGAIN_S))
        return {};
    if (changed)
        sent_ = target;
    sent_t_ = t;
    return std::nearbyint(*sent_);
}

std::optional<double> hand_at(const std::vector<HandPlace>& places, double t) {
    auto next = std::find_if(places.begin(), places.end(),
                             [t](const HandPlace& place) { return place.time > t; });
    if (next == places.begin())
        return {};
    const HandPlace& from = *(next - 1);
    if (!from.height || next == places.end() || !next->height)
        return from.height;
    const double x = (t - from.time) / (next->time - from.time);
    return *from.height + (*next->height - *from.height) * x * x * x * (10 + x * (6 * x - 15));
}

// --- The closed loop -----------------------------------------------------------------------------

Config stand_in_limits(Config config) {
    config.usable_min = 50;
    config.usable_max = 950;
    config.wave_speed_max = 0;
    return config;
}

FlightResult simulate(const Config& config, const Model& believed, const Model& truth,
                      const Flight& flight) {
    constexpr double RATE = 60, DT = 1 / RATE;
    constexpr double KP = 8, KI = 6, KD = 0.6, INTEGRAL_LIMIT = 600;  // the stand-in controller
    constexpr long long BOARD = 0x3C0FFEE1, VISION = 0x2B1D0C02, MODEL = 0x4D0DE104,
                        GATEWAY = 0x5A7E1A05,
                        TRAJECTORY = 0x4D0DE103;  // session ids
    constexpr double HAND_SHAKES = 0.6;           // mm, from one frame to the next

    FlightResult out;
    Random random(flight.seed);
    Trajectory trajectory(config, believed);
    GhostBall ghost(config, believed);
    Plant plant{truth,
                config.rig,
                {flight.from_grille ? config.rig.floor : trajectory.sample(0).position, 0, 0,
                 flight.from_grille ? 0 : truth.hover_rpm},
                flight.from_grille ? 0 : truth.hover_rpm};
    ZoneGame game;
    Player player{1000 * truth.hover_rpm / truth.bottom_max_rpm};
    std::string state = flight.from_grille ? "idle" : "run";
    double integral = 0;
    std::optional<double> previous;  // height one frame ago
    bool gaming = false;
    size_t next = 0;
    HandFollower follower;

    const auto frames = static_cast<size_t>(rounded(flight.duration_s * RATE));
    for (size_t frame = 0; frame < frames; ++frame) {
        const double t = frame * DT;
        const long long t_ms = rounded(t * 1000);

        for (; next < flight.changes.size() && flight.changes[next].time <= t; ++next) {
            // As a message, so a scenario goes through the same checks as the dashboard's commands.
            const Change& change = flight.changes[next];
            const std::string sent =
                write_command(GATEWAY, t_ms, next + 1, change.parameter, change.value);
            const Command command = read_command(Json(sent));
            const Decision answer = carry_out(trajectory, t, command);
            out.answers.push_back({change, answer});
            if (!flight.record)
                continue;
            out.session.push_back({t_ms, sent, "m4", true});
            out.session.push_back({t_ms + 1, write_ack(TRAJECTORY, t_ms, command, answer), "m4"});
        }

        HandReading hand;
        hand.on = !flight.hand.empty();
        hand.height = hand_at(flight.hand, t);
        if (hand.height)
            *hand.height += random.normal(HAND_SHAKES);
        else
            hand.note = "no hand";
        auto from_camera = [&](const std::string& setting, const Value& value) {
            // M2 sends its commands straight to M4: the gateway sees only the answers.
            const Command command = read_command(
                Json(write_command(VISION, t_ms, ++out.hand_commands, setting, value)));
            const Decision answer = carry_out(trajectory, t, command);
            if (!answer.accepted)
                out.hand_refusals.push_back({t, answer.reason});
            if (flight.record)
                out.session.push_back(
                    {t_ms + 1, write_ack(TRAJECTORY, t_ms, command, answer), "m4"});
        };
        if (hand.on && frame == 0)
            from_camera("mode", std::string("hold"));  // no wave while the hand gives the height
        if (auto wanted = hand.on ? follower.step(t, hand.height) : std::nullopt)
            from_camera("centre", *wanted);

        const double measured =
            plant.ball.height + (flight.noise_mm > 0 ? random.normal(flight.noise_mm) : 0);
        const TargetPoint target = trajectory.point(t);

        if (flight.fault_at_s && t >= *flight.fault_at_s) {
            state = "fault";
        } else if (state == "idle" && t >= 1) {
            state = "launch";
        } else if (state == "launch" && measured > 30) {
            state = "run";
            integral = 0;
            previous.reset();
        }

        const bool game_now =
            flight.play_game && state == "run" && trajectory.settings().mode == "game";
        if (game_now && !gaming) {
            game.start(t, random);
            player = {player.hover};
        }
        if (!game_now && gaming) {
            integral = 0;
            previous.reset();
        }
        gaming = game_now;

        double wanted = 0, top_power = 0;
        int feed_forward = flight.feed_forward ? target.feed_forward : 0, assist = 0;
        if (gaming) {  // the blower follows the player's knob
            game.step(t, DT, measured, random);
            if (game.phase == "playing") {
                double knob = player.turn(t, DT, measured, game.zone_centre(), random);
                if (knob > 0)
                    wanted = std::max(knob * truth.bottom_max_rpm / 1000, truth.bottom_min_rpm);
            }
        } else if (state == "run") {
            double error = target.height - measured;
            integral = std::clamp(integral + KI * error * DT, -INTEGRAL_LIMIT, INTEGRAL_LIMIT);
            double slowing = previous ? -KD * (measured - *previous) / DT : 0;
            wanted = std::clamp(believed.hover_rpm + KP * error + integral + slowing + feed_forward,
                                truth.bottom_min_rpm, truth.bottom_max_rpm);
            assist = flight.feed_forward ? target.assist : 0;
            top_power = truth.assist_duty[assist];
            previous = measured;
        } else if (state == "launch") {
            wanted = believed.hover_rpm * 1.15;
        }
        out.frames.push_back(
            {t, target.height, plant.ball.height, feed_forward, assist, gaming, hand.height});

        if (flight.record) {
            out.session.push_back(
                {t_ms + 2,
                 write_height(VISION, t_ms, measured, plant.ball.velocity, int(frame), RATE, hand),
                 "m2"});
        }
        if (flight.record && frame % 2 == 0) {
            // Whole numbers, as they arrive over the network.
            Status s;
            const std::string mode = trajectory.settings().mode;
            s.header = {"status", "m3", BOARD, t_ms + 5000};
            s.state = state;
            s.mode = mode == "sine" || mode == "asymmetric" ? "wave" : mode;
            if (!gaming)
                s.target = std::nearbyint(target.height);
            s.height = std::nearbyint(measured);
            s.bottom_rpm = std::nearbyint(plant.bottom_rpm);
            s.bottom_power = std::nearbyint(1000 * plant.bottom_rpm / truth.bottom_max_rpm);
            s.top_power = top_power;
            if (state == "fault")
                s.fault = "m1_fault";
            if (gaming) {
                s.game_phase = game.phase;
                s.game_score = game.score;
                s.game_zone = game.zone;
                s.game_in_zone = game.in_zone;
            }
            out.session.push_back({t_ms + 3, write_status(s), "m3"});
            out.statuses.push_back(s);
            const int restarts = ghost.restarts;
            if (auto height = ghost.update(s)) {
                out.session.push_back(
                    {t_ms + 4, write_model_height(MODEL, t_ms, *height, ghost.restarts != restarts),
                     "m4"});
                out.ghost.push_back({frame, *height});
            }
        }
        plant.step(wanted, top_power, DT);
    }
    return out;
}

double FlightResult::tracking_error(double skip_s) const {
    double sum = 0, count = 0;
    for (const Frame& f : frames) {
        if (f.time >= skip_s) {
            sum += (f.height - f.target) * (f.height - f.target);
            ++count;
        }
    }
    return std::sqrt(sum / count);
}

std::optional<std::pair<double, double>> FlightResult::behind_hand() const {
    constexpr size_t LONGEST = 180, SKIP = 180;  // frames: a delay of up to 3 s; the launch
    std::optional<std::pair<double, double>> best;
    for (size_t delay = 0; delay <= LONGEST; ++delay) {
        double sum = 0, count = 0;
        for (size_t i = SKIP + LONGEST; i < frames.size(); ++i) {
            // Only while the hand is there, from the moment on when the ball may be with it.
            const auto &then = frames[i - delay].hand, &before = frames[i - LONGEST].hand;
            if (!then || !before || !frames[i].hand)
                continue;
            sum += (frames[i].height - *then) * (frames[i].height - *then);
            ++count;
        }
        if (count > 0 && (!best || std::sqrt(sum / count) < best->second))
            best = {delay / 60.0, std::sqrt(sum / count)};
    }
    return best;
}

// --- Synthetic characterization ------------------------------------------------------------------

std::vector<Run> characterize(const Model& truth, const Rig& rig, unsigned seed,
                              double height_noise) {
    struct Part {
        double seconds, rpm, top_power;
    };
    constexpr int REPEATS = 3;
    Random random(seed);
    std::vector<Run> runs;

    // One run: the blowers follow the plan; start_height 0 means there is no ball in the tube.
    auto measure = [&](const char* test, const std::vector<Part>& plan, double start_height = 0) {
        const double start_rpm = plan[0].rpm;
        Plant plant{
            truth,
            rig,
            {start_height, start_height > 0 ? truth.steady_velocity(start_rpm) : 0, 0, start_rpm},
            start_rpm};
        Run run;
        run.number = static_cast<int>(runs.size()) + 1;
        run.test = test;
        for (const Part& part : plan) {
            for (long long i = 0; i < rounded(part.seconds * 60); ++i) {
                run.time.push_back(run.time.size() / 60.0);
                run.wanted_rpm.push_back(part.rpm);
                run.bottom_rpm.push_back(part.rpm);
                run.top_power.push_back(part.top_power);
                run.height.push_back(start_height > 0
                                         ? plant.ball.height + random.normal(height_noise)
                                         : std::nan(""));
                plant.step(part.rpm, part.top_power, 1 / 60.0);
            }
        }
        runs.push_back(std::move(run));
    };

    const double hover = truth.hover_rpm;
    const double low = truth.bottom_min_rpm;
    const double span = truth.bottom_max_rpm - low;
    std::vector<Part> sweep;
    for (int level = 0; level < 8; ++level)
        sweep.push_back({1.5, low + span * level / 7, 0});
    for (int i = 0; i < REPEATS; ++i)
        measure("speed_sweep", sweep);

    const double slow = low + 0.3 * span, fast = low + 0.7 * span;
    for (int i = 0; i < REPEATS; ++i)
        measure("speed_step", {{0.8, slow, 0}, {1.2, fast, 0}, {1.2, slow, 0}});

    // The ball rises and falls about 110 mm with the blower a little above and below hover.
    for (double size : {0.02, 0.04, 0.06}) {
        for (int i = 0; i < REPEATS; ++i) {
            double leg = 110 / (truth.terminal_velocity * size);
            double up = hover * (1 + size);
            double down = hover * (1 - size);
            measure(
                "ball_step",
                {{0.6, hover, 0}, {leg, up, 0}, {2 * leg, down, 0}, {leg, up, 0}, {0.4, hover, 0}},
                420 + 60 * i);
        }
    }

    // The ball sinks slowly; then the top blower is switched on at each assist level.
    const double sink = 0.02;
    const double sinking = hover * (1 - sink);
    for (int level = 1; level <= 3; ++level) {
        for (int i = 0; i < REPEATS; ++i) {
            double gain = truth.assist_rpm(level) / hover - sink;
            double rise = std::min(1.6, 0.6 + 140 / std::max(truth.terminal_velocity * gain, 1.0));
            measure("top_assist",
                    {{1, sinking, 0},
                     {rise, sinking, double(truth.assist_duty[level])},
                     {1, sinking, 0}},
                    380 + 50 * i);
        }
    }
    return runs;
}

// --- Scenario file -------------------------------------------------------------------------------

Flight load_scenario(const fs::path& path) {
    const std::vector<std::string> settings{
        "mode",      "centre",          "upper_amplitude", "lower_amplitude",
        "frequency", "rise_fall_ratio", "top_assist",      "feed_forward"};
    const std::vector<std::string> top_keys{"duration_s", "model_file", "noise_mm", "fault_at_s"};
    auto contains = [](const std::vector<std::string>& list, const std::string& x) {
        return std::find(list.begin(), list.end(), x) != list.end();
    };
    auto join = [](const std::vector<std::string>& list) {
        std::string out;
        for (auto& x : list)
            out += (out.empty() ? "" : ", ") + x;
        return out;
    };
    auto number = [](const Value& value, const std::string& label) {
        double x;
        if (!to_number(value, x))
            throw Error(label + " must be a number, got " + show(value));
        return x;
    };

    const auto tables = parse_toml(read_file(path));
    Flight flight;
    flight.noise_mm = 1;
    flight.from_grille = flight.play_game = flight.record = true;
    flight.seed = 396;
    std::string model_file = "demo/model_parameters.json";
    for (auto& [key, value] : tables[0].entries) {
        if (!contains(top_keys, key))
            throw Error("unknown key " + key + "; allowed: " + join(top_keys) + ", [[command]]");
        if (key == "model_file") {
            auto text = std::get_if<std::string>(&value);
            if (!text || text->empty())
                throw Error("model_file must be a path in quotes");
            model_file = *text;
        } else if (key == "duration_s") {
            flight.duration_s = number(value, key);
        } else if (key == "noise_mm") {
            flight.noise_mm = number(value, key);
        } else {
            flight.fault_at_s = number(value, key);
        }
    }
    flight.model_file = MODULE_DIR / fs::u8path(model_file);
    const double duration = flight.duration_s;
    auto in_flight = [&](double t, const std::string& label) {
        if (t < 0 || t >= duration)
            throw Error(label + format(" %g is outside the flight (0 to %g s)", t, duration));
    };
    if (duration < 5 || duration > 600)
        throw Error("duration_s must be between 5 and 600 s");
    if (flight.noise_mm < 0 || flight.noise_mm > 20)
        throw Error("noise_mm must be between 0 and 20");
    if (flight.fault_at_s)
        in_flight(*flight.fault_at_s, "fault_at_s");

    int commands = 0;
    for (size_t i = 1; i < tables.size(); ++i) {
        const TomlTable& command = tables[i];
        if (command.name == "hand" && command.is_block) {
            HandPlace place;
            const std::string label = format("hand %d", int(flight.hand.size()) + 1);
            const Value *at = command.find("at_s"), *height = command.find("height");
            for (auto& [key, value] : command.entries)
                if (key != "at_s" && key != "height")
                    throw Error(label + ": unknown key '" + key + "'; allowed: at_s, height");
            if (!at)
                throw Error(label + " has no at_s (the time the hand is there)");
            place.time = number(*at, label + ": at_s");
            in_flight(place.time, label + ": at_s");
            if (!flight.hand.empty() && place.time <= flight.hand.back().time)
                throw Error(label + ": the [[hand]] blocks must be in the order of their times");
            if (height) {
                place.height = number(*height, label + ": height");
                if (*place.height < 0 || *place.height > 1000)
                    throw Error(label + ": height must be between 0 and 1000 mm");
            }
            flight.hand.push_back(place);
            continue;
        }
        const std::string label = format("command %d", ++commands);
        if (command.name != "command" || !command.is_block)
            throw Error("commands are written as [[command]] blocks, a hand as [[hand]] blocks");
        const Value* at = command.find("at_s");
        if (!at)
            throw Error(label + " has no at_s (the time it is sent)");
        const double time = number(*at, label + ": at_s");
        in_flight(time, label + ": at_s");
        if (command.entries.size() == 1)
            throw Error(label + " has no setting; use one of " + join(settings));
        for (auto& [key, value] : command.entries) {
            if (key == "at_s")
                continue;
            if (!contains(settings, key))
                throw Error(label + ": unknown setting '" + key + "'; allowed: " + join(settings));
            flight.changes.push_back({time, key, value});
        }
    }
    std::stable_sort(flight.changes.begin(), flight.changes.end(),
                     [](const Change& a, const Change& b) { return a.time < b.time; });
    return flight;
}

std::string summary(const Flight& flight, const FlightResult& result) {
    std::string text = format("Flight: %g s on the synthetic rig, camera noise %g mm\n",
                              flight.duration_s, flight.noise_mm);
    if (flight.fault_at_s)
        text += format("Fault: the control board reports a fault at %g s\n", *flight.fault_at_s);
    text += '\n';
    if (result.answers.empty() && flight.hand.empty())
        text += "No commands in the scenario: the ball holds the default settings.\n";
    int refused = 0;
    for (auto& [change, answer] : result.answers) {
        text += format("%6.1f s  %s = %s", change.time, change.parameter.c_str(),
                       show(change.value).c_str());
        text += answer.accepted ? "  -> accepted\n" : "  -> REFUSED: " + answer.reason + "\n";
        refused += !answer.accepted;
    }

    // The errors count only while M4 flies the ball: 3 s after the launch, not in a game (and the 3
    // s of climbing after it), not after a fault.
    const double end = flight.fault_at_s.value_or(flight.duration_s);
    double tracking = 0, frames = 0, gap = 0, samples = 0, game_end = -3;
    for (const Frame& f : result.frames) {
        if (f.game)
            game_end = f.time;
        if (f.time < 3 || f.time >= end || f.time <= game_end + 3)
            continue;
        tracking += (f.height - f.target) * (f.height - f.target);
        ++frames;
    }
    for (auto& [frame, height] : result.ghost) {
        const Frame& f = result.frames[frame];
        if (f.time < 3 || f.time >= end)
            continue;
        gap += (height - f.height) * (height - f.height);
        ++samples;
    }
    if (frames > 0) {
        text +=
            format("\nBall vs target after launch (RMS): %.1f mm\n", std::sqrt(tracking / frames));
    }
    if (samples > 0)
        text += format("Ghost ball vs ball (RMS): %.1f mm\n", std::sqrt(gap / samples));
    if (!flight.hand.empty()) {
        for (auto& [time, reason] : result.hand_refusals)
            text += format("%6.1f s  a height of the hand was REFUSED: ", time) + reason + "\n";
        text += format("Hand tracking: %d commands to M4, refused: %d\n", result.hand_commands,
                       int(result.hand_refusals.size()));
        if (auto behind = result.behind_hand())
            text += format("The ball follows the hand %.1f s later, %.0f mm beside its way (RMS)\n",
                           behind->first, behind->second);
    }
    return text + format("Commands: %d, refused: %d\n", int(result.answers.size()), refused);
}

// --- Session file --------------------------------------------------------------------------------

// The gateway's log format: a header line, then one message per line with its receive time.
void write_session(const fs::path& path, std::vector<SessionLine> lines) {
    std::stable_sort(lines.begin(), lines.end(), [](const SessionLine& a, const SessionLine& b) {
        return a.received_ms < b.received_ms;
    });
    std::string text = "{\"log\":\"" UC_LOG_KIND "\",\"contract\":\"" UC_VERSION_STR
                       "\",\"started\":\"synthetic\"}\n";
    for (const SessionLine& line : lines) {
        text += "{\"rx\":" + std::to_string(line.received_ms) + ",\"dir\":\"" +
                (line.from_gateway ? "out" : "in") + "\",\"peer\":\"" + line.peer +
                "\",\"msg\":" + line.message + "}\n";
    }
    write_file(path, text);
}

}  // namespace m4
