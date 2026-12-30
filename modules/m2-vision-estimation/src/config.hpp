// Settings: one JSON file plus a camera profile.
//
// config/m2_config.example.json holds every setting; config/m2_config.json (not committed) or the
// file given with --config overrides it key by key. Relative paths start at the module folder.
#pragma once
#include <optional>

#include "common.hpp"

namespace m2 {

struct Band {  // image rows y0..y1 and columns x0..x1 (end not included)
    int y0 = 0, y1 = 0, x0 = 0, x1 = 0;
};

struct CameraProfile {
    std::string name;
    std::vector<std::string> backends;
    std::string fourcc;
    // Settings in the order they are applied; `auto_*` first, or the driver refuses the manual
    // ones.
    std::vector<std::pair<std::string, double>> settings;
};

struct Config {
    struct {
        int index, width, height;
        double fps;
        std::string profile;
    } camera;

    struct {
        Band ball_strip, mark_band;
        std::vector<double> mark_heights_mm;
        double principal_col, marks_distance_mm, ball_behind_marks_mm, ball_diameter_mm;
        double tube_min_mm, tube_max_mm;
        int calibration_degree;
    } geometry;

    struct {
        int threshold, mark_yellow, open_kernel_px;
        double area_min_ratio, area_max_ratio, circularity_min;
    } detection;

    struct {
        double jump_limit_mm;
        int reacquire_frames;
        double fps_floor, fps_window_s, fps_min_span_s;
        double mark_check_interval_s, mark_tolerance_px;
    } checks;

    struct Estimator {
        double filter_strength, accel_agile_mm_s2, accel_smooth_min_mm_s2, meas_sigma_mm;
        double blend_start_mm, blend_width_mm, gate_sigma, gate_min_mm;
        int bridge_max_frames;
        double bridge_max_s;
        int warmup_frames;
        double camera_delay_ms;
    } estimator;

    struct Hand {
        Band zone;              // where the hand is looked for, beside the tube
        int threshold;          // brightness of the hand above black, grey levels
        int above_panel;        // and above the black panel, which is grey in strong light
        int background_margin;  // and above the learned background, if there is one
        double tip_mm;          // length of the hand, from the fingertips, that gives the height
        double thickness_min_mm, thickness_max_mm;
        double width_min_mm;   // shorter blobs (across the picture) are not a hand
        int acquire_frames;    // the hand must be seen this long before the ball follows
        double jump_limit_mm;  // a faster hand is taken as lost and found again
        double smooth_s;       // time constant of the filter on the hand's height
        double offset_mm;      // ball centre above (+) or below (-) the middle of the hand
        double target_min_mm, target_max_mm;
        double deadband_mm, send_interval_s, repeat_s;
        std::string host;  // M4's trajectory program
        int port;
    } hand;

    struct {
        std::string serial_port;  // empty = no serial output
        int serial_baud;
        std::vector<std::pair<std::string, int>> udp_targets;
        int command_port;
        std::string command_bind;
    } outputs;

    fs::path calibration_file;

    static Config load(const std::string& file = "");
};

fs::path module_path(const std::string& relative);           // absolute paths stay as they are
std::string system_name();                                   // "linux", "darwin" or "windows"
CameraProfile load_camera_profile(const std::string& name);  // "auto" = the system's own

}  // namespace m2
