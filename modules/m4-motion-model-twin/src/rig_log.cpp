#include "rig_log.hpp"

#include <sstream>

namespace m4 {
namespace {

const double LONGEST_GAP_S = 0.25;  // more than one missing line: a new run starts
const double SHORTEST_RUN_S = 3;    // the rest of a flight that is too short to fit

// The throttle in the contract's rpm field: ESC pulse = 1000 us + value / 20.
double throttle(double pulse_us) {
    return (pulse_us - 1000) * 20;
}

struct Sample {
    double time, ball, wanted_us, applied_us;
};

// False for a line of text and for a line that was damaged on the way.
bool read_sample(const std::string& line, Sample& s) {
    double target, hover_us;
    int used = 0;
    return std::sscanf(line.c_str(), "%lf,%lf,%lf,%lf,%lf,%lf%n", &s.time, &target, &s.ball,
                       &s.wanted_us, &s.applied_us, &hover_us, &used) == 6 &&
           used == static_cast<int>(line.find_last_not_of("\r") + 1);
}

void add_sample(std::vector<Run>& runs, Sample s, double run_s) {
    // The board prints every 0.1 s and rounds the time to 0.1 s: now and then two lines get the
    // same time, and the one after them seems to come 0.2 s later.
    if (!runs.empty() && s.time == runs.back().time.back())
        s.time += 0.1;
    if (runs.empty() || s.time - runs.back().time.back() > LONGEST_GAP_S ||
        s.time - runs.back().time.front() >= run_s) {
        runs.emplace_back();
        runs.back().test = "flight";
    }
    Run& run = runs.back();
    // In a dataset a throttle holds until the next row. It changes many times between two lines of
    // the log, so a row gets the mean of its own line and the next one.
    if (!run.time.empty())
        run.bottom_rpm.back() = (run.bottom_rpm.back() + throttle(s.applied_us)) / 2;
    run.time.push_back(s.time);
    run.wanted_rpm.push_back(throttle(s.wanted_us));
    run.bottom_rpm.push_back(throttle(s.applied_us));
    run.top_power.push_back(0);
    run.height.push_back(s.ball);
}

}  // namespace

std::vector<RigFlight> read_rig_log(const fs::path& path, double run_s) {
    std::vector<RigFlight> flights;
    std::istringstream text(read_file(path));
    std::string line;
    bool flying = false;
    // The texts are the ones esp32_rig prints (modules/m3-control-firmware/src/firmware/rig).
    auto says = [&](const char* words) {
        return line.find(words) != std::string::npos;
    };
    while (std::getline(text, line)) {
        Sample s;
        if (says("TOP KALKTI")) {  // the ball has lifted
            flying = true;
            flights.emplace_back();
            // The cap changes how the ball answers the throttle: one model cannot describe both.
            if (!says("KAPAKLI"))
                flights.back().problem = "without the cap";
        } else if (!flying) {
            continue;
        } else if (says("HAT UYARISI")) {
            flights.back().problem = "M1 was silent for a while";
        } else if (says("UCUS DURDU")) {
            flights.back().problem = "stopped by a fault";
            flying = false;
        } else if (says("DURDU")) {
            flying = false;
        } else if (read_sample(line, s)) {
            add_sample(flights.back().runs, s, run_s);
        }
    }
    for (RigFlight& flight : flights) {
        auto& runs = flight.runs;
        runs.erase(std::remove_if(runs.begin(), runs.end(),
                                  [](const Run& run) {
                                      return run.time.back() - run.time.front() < SHORTEST_RUN_S;
                                  }),
                   runs.end());
    }
    return flights;
}

}  // namespace m4
