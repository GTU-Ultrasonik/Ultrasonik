#include "config.hpp"

namespace m2 {

fs::path module_path(const std::string& relative) {
    const fs::path path = fs::u8path(relative);
    return path.is_absolute() ? path : fs::u8path(M2_MODULE_DIR) / path;
}

std::string system_name() {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "darwin";
#else
    return "linux";
#endif
}

namespace {

Band band(const Json& group, const std::string& key) {
    const std::vector<double> v = group.numbers(key);
    if (v.size() != 4 || v[0] < 0 || v[1] <= v[0] || v[2] < 0 || v[3] <= v[2])
        throw Error("'" + key + "' must be [first row, last row, first column, last column]");
    return {static_cast<int>(v[0]), static_cast<int>(v[1]), static_cast<int>(v[2]),
            static_cast<int>(v[3])};
}

}  // namespace

Config Config::load(const std::string& file) {
    Json all = Json::parse(read_file(module_path("config/m2_config.example.json")));
    const fs::path own = file.empty() ? module_path("config/m2_config.json") : fs::u8path(file);
    if (!file.empty() || fs::exists(own))
        all.merge(Json::parse(read_file(own)));

    Config c;
    const Json& cam = all.at("camera");
    c.camera = {cam.whole("index"), cam.whole("width"), cam.whole("height"), cam.num("fps"),
                cam.str_or("profile", "auto")};

    const Json& g = all.at("geometry");
    c.geometry = {band(g, "ball_strip"),        band(g, "mark_band"),
                  g.numbers("mark_heights_mm"), g.num("principal_col"),
                  g.num("marks_distance_mm"),   g.num("ball_behind_marks_mm"),
                  g.num("ball_diameter_mm"),    g.num("tube_min_mm"),
                  g.num("tube_max_mm"),         g.whole("calibration_degree")};

    const Json& d = all.at("detection");
    c.detection = {d.whole("threshold"),    d.whole("mark_threshold"), d.whole("open_kernel_px"),
                   d.num("area_min_ratio"), d.num("area_max_ratio"),   d.num("circularity_min")};

    const Json& k = all.at("checks");
    c.checks = {k.num("jump_limit_mm"),    k.whole("reacquire_frames"),
                k.num("fps_floor"),        k.num("fps_window_s"),
                k.num("fps_min_span_s"),   k.num("mark_check_interval_s"),
                k.num("mark_tolerance_px")};

    const Json& e = all.at("estimator");
    c.estimator = {
        e.num("filter_strength"), e.num("accel_agile_mm_s2"), e.num("accel_smooth_min_mm_s2"),
        e.num("meas_sigma_mm"),   e.num("blend_start_mm"),    e.num("blend_width_mm"),
        e.num("gate_sigma"),      e.num("gate_min_mm"),       e.whole("bridge_max_frames"),
        e.num("bridge_max_s"),    e.whole("warmup_frames"),   e.num("camera_delay_ms")};

    const Json& h = all.at("hand");
    c.hand = {band(h, "zone"),
              h.whole("threshold"),
              h.whole("background_margin"),
              h.num("tip_mm"),
              h.num("thickness_min_mm"),
              h.num("thickness_max_mm"),
              h.num("width_min_mm"),
              h.whole("acquire_frames"),
              h.num("jump_limit_mm"),
              h.num("smooth_s"),
              h.num("offset_mm"),
              h.num("target_min_mm"),
              h.num("target_max_mm"),
              h.num("deadband_mm"),
              h.num("send_interval_s"),
              h.num("repeat_s"),
              h.str_or("target_host", "127.0.0.1"),
              h.whole("target_port")};

    const Json& o = all.at("outputs");
    c.outputs.serial_port = o.str_or("serial_port", "");
    c.outputs.serial_baud = o.whole("serial_baud");
    for (const Json& target : o.at("udp_targets").items) {
        if (target.items.size() != 2)
            throw Error("'udp_targets' must be a list of [host, port]");
        c.outputs.udp_targets.emplace_back(target.items[0].text,
                                           static_cast<int>(target.items[1].number));
    }
    c.outputs.command_port = o.whole("command_port");
    c.outputs.command_bind = o.str_or("command_bind", "0.0.0.0");
    c.calibration_file = module_path(all.str_or("calibration_file", "config/calibration.json"));
    return c;
}

CameraProfile load_camera_profile(const std::string& name) {
    const std::string file = name.empty() || name == "auto" ? system_name() : name;
    const Json all =
        Json::parse(read_file(module_path("config/camera_profiles/" + file + ".json")));
    CameraProfile p;
    p.name = file;
    for (const Json& item : all.at("backends").items)
        p.backends.push_back(item.text);
    p.fourcc = all.str_or("fourcc", "");
    for (const char* key : {"buffer_size", "auto_gain", "auto_exposure", "auto_white_balance",
                            "autofocus", "gain", "exposure", "white_balance", "focus"})
        if (const Json* value = all.find(key); value && value->kind == Json::NUMBER)
            p.settings.emplace_back(key, value->number);
    return p;
}

}  // namespace m2
