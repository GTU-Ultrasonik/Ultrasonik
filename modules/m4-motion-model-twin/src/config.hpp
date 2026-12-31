// Files M4 reads before it runs: config/m4.toml, the scenario files and the model file.
#pragma once
#include <filesystem>
#include <map>

#include "model.hpp"

namespace m4 {

namespace fs = std::filesystem;

// modules/m4-motion-model-twin; CMake sets it.
// "inline": one path for the whole program, made before any global that uses it. With a copy per
// file, a global in one file could read another file's copy before it was made (it crashed with
// GCC 15 on Ubuntu 26.04).
inline const fs::path MODULE_DIR = fs::u8path(M4_MODULE_DIR);

// --- TOML ----------------------------------------------------------------------------------------
// The part of TOML our files use: [section], [[block]], key = text / number / true / false and
// # comments.

struct TomlTable {
    std::string name;       // "" for the lines above the first section
    bool is_block = false;  // written as [[name]]
    std::vector<std::pair<std::string, Value>> entries;

    const Value* find(const std::string& key) const;
};

std::vector<TomlTable> parse_toml(const std::string& text);  // throws Error with line and column

// --- Configuration -------------------------------------------------------------------------------

// The settings an operator can change while the program runs.
struct Settings {
    std::string mode;  // hold, sine, asymmetric or game
    double centre = 0, upper_amplitude = 0, lower_amplitude = 0, frequency = 0, rise_fall_ratio = 1;
    int top_assist = 0;        // how much the top blower may help, 0 to 1000
    bool feed_forward = true;  // send the blower speed the motion needs along with the heights

    bool operator==(const Settings& o) const {
        return mode == o.mode && centre == o.centre && upper_amplitude == o.upper_amplitude &&
               lower_amplitude == o.lower_amplitude && frequency == o.frequency &&
               rise_fall_ratio == o.rise_fall_ratio && top_assist == o.top_assist &&
               feed_forward == o.feed_forward;
    }
};

// config/m4.toml; the comments there explain every value.
struct Config {
    // [network]
    std::string trajectory_host, model_host, control_board_host, gateway_host;
    int trajectory_port = 0, model_port = 0, control_board_port = 0, gateway_port = 0;
    // [trajectory]
    double send_rate_hz = 0, centre_step_min_s = 0, follow_step_min_s = 0;
    double frequency_ramp_min_s = 0, wave_stop_min_s = 0;
    int horizon_ms = 0, point_interval_ms = 0;
    Settings defaults;  // [defaults]
    // [limits]
    double usable_min = 0, usable_max = 0;
    double frequency_min = 0, frequency_max = 0;
    double wave_speed_max = 0;  // 0: no limit
    double ratio_min = 0, ratio_max = 0;
    // [feasibility]
    double steady_share = 0, centre_step_share = 0, frequency_ramp_share = 0;
    // [model]
    fs::path model_file;
    double camera_delay_s = 0;
    // [ghost]
    double reset_gap = 0, correction_time_s = 0, max_step_s = 0, restart_after_s = 0;
    Rig rig;  // [rig]
};

Config load_config(const fs::path& path = MODULE_DIR / "config" / "m4.toml");

// --- Model file ----------------------------------------------------------------------------------

Model load_model(const fs::path& path);  // throws Error
// Writes the model file. `fit` is a JSON object that tells how the numbers were found.
void save_model(const fs::path& path, const Model& model, const std::string& source,
                const std::string& fit = "{}");
// The model from the file or, with a warning in the log, the built-in one. `found` tells which.
Model load_model_or_builtin(const fs::path& path, bool& found);

std::string read_file(const fs::path& path);  // throws Error
void write_file(const fs::path& path, const std::string& text);
inline bool log_info = true;                              // the tests turn the INFO lines off
void log(const char* level, const std::string& message);  // one line with the time on stderr

}  // namespace m4
