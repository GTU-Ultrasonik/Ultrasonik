// Turns the flight logs of the rig into a dataset for the fit.
//
// scripts/rig/start_rig.sh saves what the control board (esp32_rig) prints. In flight that is ten
// lines a second, between lines of text:
//   seconds,target_mm,ball_mm,wanted_us,applied_us,hover_us
#pragma once
#include "fitting.hpp"

namespace m4 {

// One of these lines.
struct RigLine {
    double time_s, target, ball, wanted_us, applied_us;
};
bool read_rig_line(const std::string& line, RigLine& out);  // false for text and damaged lines
double throttle_of(double pulse_us);  // as M1 and M3 write it in the contract's rpm field

// One flight, from the moment the ball lifts: a ball on the grille does not follow the model.
struct RigFlight {
    std::string problem;    // why the fit must not use it, empty for a good flight
    std::vector<Run> runs;  // the flight cut into runs of run_s seconds
};

std::vector<RigFlight> read_rig_log(const fs::path& path, double run_s);

}  // namespace m4
