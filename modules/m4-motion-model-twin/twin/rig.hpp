// What the twin shows, without drawing it: the parts of the rig from the dimension sheet, and the
// picture of the rig at one moment from the recorded or live messages.
#pragma once
#include <map>

#include "messages.hpp"
#include "shapes.hpp"

namespace m4 {

// --- Parts of the rig ----------------------------------------------------------------------------
// Millimetres at real scale. y points up; y = 0 is the top of the bottom grille, as in every
// message.

using Part = Solid;

using Sheet = std::map<std::string, double>;  // sizes by name, e.g. "tube.length"

Sheet load_sheet(const fs::path& path = MODULE_DIR /
                                        "config/dimension_sheet.json");  // throws Error
std::vector<Part> build_rig(const Sheet& sheet);

// --- Messages over time --------------------------------------------------------------------------

// Samples in the order of the gateway's receive time (ms).
template <class T>
class Timeline {
public:
    struct Sample {
        double start;
        T value;
    };

    void add(double time, T value) {
        auto place = std::upper_bound(samples_.begin(), samples_.end(), time,
                                      [](double t, const Sample& s) { return t < s.start; });
        samples_.insert(place, {time, std::move(value)});
    }
    // The last sample at time t and the one after it; null where there is none.
    std::pair<const Sample*, const Sample*> around(double t) const {
        auto next = std::upper_bound(samples_.begin(), samples_.end(), t,
                                     [](double x, const Sample& s) { return x < s.start; });
        return {next == samples_.begin() ? nullptr : &*(next - 1),
                next == samples_.end() ? nullptr : &*next};
    }
    void forget_before(double t) {  // keeps the last sample before t
        auto next = std::upper_bound(samples_.begin(), samples_.end(), t,
                                     [](double x, const Sample& s) { return x < s.start; });
        if (next - samples_.begin() > 1)
            samples_.erase(samples_.begin(), next - 1);
    }
    bool empty() const { return samples_.empty(); }

private:
    std::vector<Sample> samples_;
};

struct SentCommand {
    long long id = 0;
    double time = 0, answered_at = -1;  // receive times (ms)
    std::string text;                   // "frequency = 0.2"
    std::string setting;                // "frequency"
    bool accepted = false;
    std::string reason;
};

// A command as it stands at the moment shown.
struct CommandLine {
    enum State { UPCOMING, SENT, ACCEPTED, REFUSED } state;
    double at_s, age_s;  // when it was sent, counted from the first message; how long ago
    std::string text, reason;
    bool goes_on = false;  // one of a stream: the hand or the phone moves the same setting on
};

// The rig at one moment.
struct View {
    bool replay = false, no_data = true;
    std::optional<Status> status;
    std::optional<double> ball, ghost;  // heights (mm)
    std::vector<CommandLine> commands;  // all that are known, oldest first
    bool hand_mode = false;             // M2 looks for a hand
    std::optional<double> hand;         // its height (mm)
    double hand_cover = 0;              // 0 to 1: a hand that comes or goes fades
    std::string hand_note;              // why there is no hand

    bool fault() const { return status && status->state == "fault"; }
    bool game() const { return status && status->mode == "game"; }
    std::string title() const;               // what the rig is doing: "Wave, running"
    std::string task() const;                // what the player has to do; "" without a game
    std::string banner() const;              // "" when all is well
    int game_phase() const;                  // the contract's number; -1 without a game
    unsigned strip_colour(int strip) const;  // LED strips as the game board lights them
};

// Heights (mm) at one moment.
struct Heights {
    std::optional<double> ball, ghost, target, hand;
};

class RigData {
public:
    // Live data is shown this late, so the next sample is there already.
    static constexpr double DELAY_MS = 100;

    // Takes one message with the time the gateway received it; false when it cannot be used.
    bool add(double rx, const JsonNode& message);
    // One line of a session log: {"rx":..,"dir":..,"peer":..,"msg":{..}}; skips the header line.
    bool add_log_line(const std::string& line);
    // One frame of the gateway's WebSocket: "data" holds several messages, "event" one.
    bool add_frame(const std::string& frame);
    View at(double t, bool replay) const;
    Heights heights_at(double t) const;
    void forget_before(double t);

    double first = 0;
    double last = -1;  // receive times of the first and the last message; last < first: none
    int used = 0, unusable = 0, restarts = 0;

private:
    static std::optional<double> height_at(const Timeline<double>& samples, double t,
                                           double max_age);

    Timeline<double> heights_, ghosts_, hands_;
    Timeline<HandReading> hand_mode_;  // empty as long as no message had a hand
    Timeline<Status> statuses_;
    std::vector<SentCommand> commands_;
};

// The gateway's clock seen from here. The message with the least delay of the last 10 s gives the
// difference between the two clocks.
class GatewayClock {
public:
    void arrived(double gateway_ms, double local_ms);
    double now(double local_ms) const { return local_ms - offsets_.front().second; }
    bool known() const { return !offsets_.empty(); }
    void reset() { offsets_.clear(); }

private:
    std::vector<std::pair<double, double>> offsets_;  // local time, local - gateway; smallest first
};

}  // namespace m4
