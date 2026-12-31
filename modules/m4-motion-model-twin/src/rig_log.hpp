// Turns the flight logs of the rig into a dataset for the fit.
//
// scripts/rig/start_rig.sh saves what the control board (esp32_rig) prints. In flight that is ten
// lines a second, between lines of text:
//   seconds,target_mm,ball_mm,wanted_us,applied_us,hover_us
#pragma once
#include "fitting.hpp"

namespace m4 {

// One flight, from the moment the ball lifts: a ball on the grille does not follow the model.
struct RigFlight {
    std::string problem;    // why the fit must not use it, empty for a good flight
    std::vector<Run> runs;  // the flight cut into runs of run_s seconds
};

std::vector<RigFlight> read_rig_log(const fs::path& path, double run_s);

}  // namespace m4
