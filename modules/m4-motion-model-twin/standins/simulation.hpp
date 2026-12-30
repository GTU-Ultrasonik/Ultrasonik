// Stand-in for the rest of the rig: M4 alone can be tested and shown with it.
//
//  - simulate():       trajectory generator -> a simple height controller (M3) -> Plant (M1 and
//                      the ball), with camera noise, the zone game (M5), the hand tracking (M2) and
//                      the messages a gateway would log;
//  - characterize():   the measurements M1's tool makes, on a plant with known coefficients;
//  - load_scenario():  a flight whose commands, and a hand to follow, come from a file in demo/.
#pragma once
#include <random>

#include "fitting.hpp"
#include "ghost.hpp"

namespace m4 {

// The simulated rig. Its coefficients differ from the built-in model on purpose: a fit that only
// returned its start values would be noticed.
const Model SYNTHETIC_RIG{2840, 1720, 0.12, 520, 0.26, 900, 4300};

// Random numbers that are the same on every computer for the same seed.
class Random {
public:
    explicit Random(unsigned seed) : engine_(seed) {}
    double normal(double deviation);
    int below(int n) { return static_cast<int>(engine_() % static_cast<unsigned>(n)); }

private:
    std::mt19937 engine_;
};

struct Change {
    double time = 0;
    std::string parameter;
    Value value;
};

// Where a hand is held at one moment; nothing: it is taken away.
struct HandPlace {
    double time = 0;
    std::optional<double> height;  // mm
};

struct Flight {
    double duration_s = 60, noise_mm = 0;
    std::vector<Change> changes;
    std::vector<HandPlace> hand;       // not empty: hand mode is on, and the ball follows it
    std::optional<double> fault_at_s;  // the control board reports a fault at this moment
    bool from_grille = false;          // start idle on the bottom grille, launch after 1 s
    bool play_game = false;            // a simulated player flies the ball in game mode
    bool feed_forward = true;
    bool record = false;  // keep the messages for a session file
    unsigned seed = 0;
    fs::path model_file;  // from the scenario file
};

struct Frame {
    double time, target, height;
    int feed_forward, assist;
    bool game;
    std::optional<double> hand;
};

struct SessionLine {
    long long received_ms;
    std::string message, peer;  // peer: the module it came from or went to
    bool from_gateway = false;
};

struct FlightResult {
    std::vector<Frame> frames;  // 60 per second
    std::vector<std::pair<Change, Decision>> answers;
    std::vector<SessionLine> session;
    std::vector<Status> statuses;
    std::vector<std::pair<size_t, double>> ghost;  // frame number, height sent as model_height
    int hand_commands = 0;
    std::vector<std::pair<double, std::string>> hand_refusals;  // time, reason
    double tracking_error(double skip_s) const;                 // RMS (mm)
    // How the ball follows the hand: the delay (s) with which its flight fits the hand's best, and
    // what is left then (RMS, mm). Nothing without a hand.
    std::optional<std::pair<double, double>> behind_hand() const;
};

// The limits of the simulated rig. Its blower is stronger than the real motor and nothing slows its
// target down, so the demo scenarios may go higher and faster than config/m4.toml allows on the
// rig.
Config stand_in_limits(Config config);

// `believed` is the model M4 works with, `plant` the simulated truth.
FlightResult simulate(const Config& config, const Model& believed, const Model& plant,
                      const Flight& flight);

// --- Hand tracking -------------------------------------------------------------------------------
// M2 in hand mode (its src/hand.cpp, with its start values): when the hand's height becomes a
// target. M4 gets the targets as `centre_mm`.
class HandFollower {
public:
    static constexpr double LOWEST = 100, HIGHEST = 900;  // mm
    static constexpr int SEEN_FRAMES = 15;                // before the ball follows
    static constexpr double EVERY_S = 0.1, AGAIN_S = 2;   // a new target; the same one again

    std::optional<double> step(double t, const std::optional<double>& hand);

private:
    int seen_ = 0;
    double last_t_ = 0, last_hand_ = 0, smooth_ = 0, sent_t_ = 0;
    std::optional<double> sent_;
};

// The hand at time t: between two places it moves smoothly.
std::optional<double> hand_at(const std::vector<HandPlace>& places, double t);

std::vector<Run> characterize(const Model& truth, const Rig& rig, unsigned seed = 396,
                              double height_noise = 1.5);

Flight load_scenario(const fs::path& path);  // throws Error
std::string summary(const Flight& flight,
                    const FlightResult& result);  // the answer to every command

void write_session(const fs::path& path, std::vector<SessionLine> lines);

// --- Zone game -----------------------------------------------------------------------------------
// The rules of M5's game board (game_core.c): seven LED strips make six zones; three seconds in the
// target zone score a point and a new zone is picked; 3 s countdown, 60 s of play.
struct ZoneGame {
    static constexpr int ZONES = 6;
    double low = 100, high = 900;  // lowest and highest strip (mm)
    std::string phase = "waiting";
    int zone = 0, score = 0;
    bool in_zone = false;

    double strip(int i) const { return low + (high - low) * i / ZONES; }
    double zone_centre() const { return (strip(zone) + strip(zone + 1)) / 2; }
    void start(double t, Random& random);
    void step(double t, double dt, double height, Random& random);

private:
    double since_ = 0, held_ = 0;
};

}  // namespace m4
