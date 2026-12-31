// Characterization dataset and the fit of the plant model to it.
//
// The fit has two steps, each on the runs that determine it:
//  1. speed limits:  lowest and highest speed of the speed sweeps, or of flights that use
//                   the whole range;
//  2. ball:          replay every run with a ball through the model, compare the heights
//                    (nonlinear least squares, Levenberg-Marquardt).
// How strongly the throttle acts on the air is fitted only when recorded flights use the whole
// range of the throttle: other tests do not show it.
// The motor has no speed signal, so its lag shows only in the ball's motion and is fitted there.
#pragma once
#include <map>

#include "config.hpp"

namespace m4 {

// --- Dataset -------------------------------------------------------------------------------------

// One uninterrupted measurement. A height is NaN where none was measured.
struct Run {
    int number = 0;
    std::string test;  // speed_sweep, speed_step, ball_step or top_assist
    std::vector<double> time, wanted_rpm, bottom_rpm, top_power, height;

    bool has_ball() const;
};

std::vector<Run> read_dataset(const fs::path& path);  // CSV; throws Error
void write_dataset(const fs::path& path, const std::vector<Run>& runs);
// Moves the heights back by the camera's delay: the height at t was measured at t + delay.
Run undo_delay(Run run, double delay_s);
// Keeps every third run with a ball back, to check the fitted model on data it has not seen.
void split_holdout(const std::vector<Run>& runs, int every, std::vector<Run>& training,
                   std::vector<Run>& holdout);

// --- Fit -----------------------------------------------------------------------------------------

struct FitResult {
    Model model;
    std::vector<std::string> fitted;  // names of the fitted numbers; the others keep their start
    double height_rms = 0, height_noise = 0;
    std::map<std::string, double> relative_error;  // standard error / value, per ball coefficient
    std::vector<std::string> notes;                // what to be careful about

    // About 1 when the rig follows the model; well above 1 when it does not.
    double mismatch() const { return height_rms / height_noise; }
    bool has(const std::string& name) const {
        return std::count(fitted.begin(), fitted.end(), name) > 0;
    }
    std::string json() const;
};

FitResult fit_model(const std::vector<Run>& runs, double camera_delay_s = 0,
                    const Model& start = {});

// RMS error (mm) when the model predicts each window of 2 s from the ball's height and velocity at
// its start and the blower speeds alone (R4.6). Height and velocity come from the first 0.2 s.
double prediction_error(const Model& model, const std::vector<Run>& runs, double camera_delay_s = 0,
                        double window_s = 2.0);

}  // namespace m4
