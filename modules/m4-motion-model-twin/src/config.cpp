#include "config.hpp"

#include <ctime>
#include <fstream>
#include <iterator>

#include "messages.hpp"
#include "uc_files.h"

namespace m4 {

// --- Files and log -------------------------------------------------------------------------------

std::string read_file(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw Error("file not found: " + path.u8string());
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

void write_file(const fs::path& path, const std::string& text) {
    if (path.has_parent_path())
        fs::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    if (!(file << text))
        throw Error("cannot write " + path.u8string());
}

void log(const char* level, const std::string& message) {
    if (!log_info && !std::strcmp(level, "INFO"))
        return;
    std::time_t now = std::time(nullptr);
    char clock[16];
    std::strftime(clock, sizeof clock, "%H:%M:%S", std::localtime(&now));
    std::fprintf(stderr, "%s %s %s\n", clock, level, message.c_str());
}

// --- TOML ----------------------------------------------------------------------------------------

const Value* TomlTable::find(const std::string& key) const {
    for (auto& [name, value] : entries)
        if (name == key)
            return &value;
    return nullptr;
}

namespace {

// Reads one line; `at` is the position in it.
struct TomlLine {
    const std::string& text;
    int line;
    size_t at = 0;

    [[noreturn]] void fail(const char* what) const {
        throw Error(format("not valid TOML: %s (at line %d, column %d)", what, line, int(at) + 1));
    }
    char peek() const { return at < text.size() ? text[at] : '\0'; }
    void skip_spaces() {
        while (peek() == ' ' || peek() == '\t')
            ++at;
    }
    void expect(char c, const char* what) {
        if (peek() != c)
            fail(what);
        ++at;
    }
    void end() {
        skip_spaces();
        if (peek() && peek() != '#')
            fail("unexpected text after the value");
    }

    std::string name() {
        skip_spaces();
        size_t begin = at;
        while (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_' || peek() == '-')
            ++at;
        if (at == begin)
            fail("a name is expected");
        std::string found = text.substr(begin, at - begin);
        skip_spaces();
        return found;
    }

    Value value() {
        skip_spaces();
        if (char quote = peek(); quote == '"' || quote == '\'') {
            std::string out;
            for (++at; peek() != quote; ++at) {
                if (!peek())
                    fail("the text has no closing quote");
                if (quote == '"' && peek() == '\\') {
                    ++at;
                    if (peek() != '\\' && peek() != '"')
                        fail("unknown escape in a text");
                }
                out += peek();
            }
            ++at;
            return out;
        }
        size_t begin = at;
        while (peek() && !std::strchr(" \t#", peek()))
            ++at;
        std::string word = text.substr(begin, at - begin);
        if (word == "true" || word == "false")
            return word == "true";
        word.erase(std::remove(word.begin(), word.end(), '_'), word.end());
        if (auto number = parse_number(word))
            return *number;
        at = begin;
        fail("a number, true, false or a text in quotes is expected");
    }
};

}  // namespace

std::vector<TomlTable> parse_toml(const std::string& text) {
    std::vector<TomlTable> tables(1);
    std::istringstream lines(text);
    std::string row;
    for (int number = 1; std::getline(lines, row); ++number) {
        if (!row.empty() && row.back() == '\r')
            row.pop_back();
        TomlLine line{row, number};
        line.skip_spaces();
        if (!line.peek() || line.peek() == '#')
            continue;
        if (line.peek() == '[') {
            TomlTable table;
            table.is_block = row.compare(line.at, 2, "[[") == 0;
            line.at += table.is_block ? 2 : 1;
            table.name = line.name();
            line.expect(']', "']' is expected");
            if (table.is_block)
                line.expect(']', "']]' is expected");
            for (auto& other : tables)
                if (other.name == table.name && !(other.is_block && table.is_block))
                    line.fail("section written twice");
            tables.push_back(table);
        } else {
            std::string key = line.name();
            if (tables.back().find(key))
                line.fail("key written twice");
            line.expect('=', "'=' is expected");
            tables.back().entries.emplace_back(key, line.value());
        }
        line.end();
    }
    return tables;
}

// --- Configuration -------------------------------------------------------------------------------

namespace {

// Reads the keys of one section; finish() complains about keys nobody asked for.
class Section {
public:
    Section(const std::vector<TomlTable>& tables, const std::string& name) : name_(name) {
        for (auto& table : tables)
            if (table.name == name)
                left_ = {table.entries.begin(), table.entries.end()};
        if (left_.empty())
            throw Error("section [" + name + "] is missing");
    }
    template <class T>
    Section& read(const std::string& key, T& out) {
        auto found = left_.find(key);
        if (found == left_.end())
            throw Error("section [" + name_ + "] is missing: " + key);
        double number;
        if constexpr (std::is_same_v<T, std::string>) {
            auto text = std::get_if<std::string>(&found->second);
            if (!text)
                wrong(key, "a text");
            out = *text;
        } else {
            if (!to_number(found->second, number))
                wrong(key, "a number");
            if (std::is_same_v<T, int> && !std::holds_alternative<long long>(found->second))
                wrong(key, "a whole number");
            out = static_cast<T>(number);
        }
        left_.erase(found);
        return *this;
    }
    void finish() {
        if (!left_.empty())
            throw Error("section [" + name_ + "] has unknown keys: " + left_.begin()->first);
    }

private:
    [[noreturn]] void wrong(const std::string& key, const char* what) {
        throw Error("[" + name_ + "] " + key + " must be " + what);
    }
    std::string name_;
    std::map<std::string, Value> left_;
};

void require(bool good, const char* message) {
    if (!good)
        throw Error(message);
}

}  // namespace

Config load_config(const fs::path& path) {
    const auto tables = parse_toml(read_file(path));
    Config c;
    int feed_forward = 1;
    std::string model_file;
    double delay_ms = 0;
    Section(tables, "network")
        .read("trajectory_bind_host", c.trajectory_host)
        .read("trajectory_port", c.trajectory_port)
        .read("model_bind_host", c.model_host)
        .read("model_port", c.model_port)
        .read("control_board_host", c.control_board_host)
        .read("control_board_port", c.control_board_port)
        .read("gateway_host", c.gateway_host)
        .read("gateway_port", c.gateway_port)
        .finish();
    Section(tables, "trajectory")
        .read("send_rate_hz", c.send_rate_hz)
        .read("horizon_ms", c.horizon_ms)
        .read("point_interval_ms", c.point_interval_ms)
        .read("centre_step_min_s", c.centre_step_min_s)
        .read("follow_step_min_s", c.follow_step_min_s)
        .read("frequency_ramp_min_s", c.frequency_ramp_min_s)
        .read("wave_stop_min_s", c.wave_stop_min_s)
        .finish();
    Section(tables, "defaults")
        .read("mode", c.defaults.mode)
        .read("centre_mm", c.defaults.centre)
        .read("upper_amplitude_mm", c.defaults.upper_amplitude)
        .read("lower_amplitude_mm", c.defaults.lower_amplitude)
        .read("frequency_hz", c.defaults.frequency)
        .read("rise_fall_ratio", c.defaults.rise_fall_ratio)
        .read("top_assist", c.defaults.top_assist)
        .read("feed_forward", feed_forward)
        .finish();
    c.defaults.feed_forward = feed_forward != 0;
    Section(tables, "limits")
        .read("usable_min_mm", c.usable_min)
        .read("usable_max_mm", c.usable_max)
        .read("frequency_min_hz", c.frequency_min)
        .read("frequency_max_hz", c.frequency_max)
        .read("wave_speed_max_mm_s", c.wave_speed_max)
        .read("rise_fall_ratio_min", c.ratio_min)
        .read("rise_fall_ratio_max", c.ratio_max)
        .finish();
    Section(tables, "feasibility")
        .read("steady_share", c.steady_share)
        .read("centre_step_share", c.centre_step_share)
        .read("frequency_ramp_share", c.frequency_ramp_share)
        .finish();
    Section(tables, "model")
        .read("parameter_file", model_file)
        .read("camera_delay_ms", delay_ms)
        .finish();
    Section(tables, "ghost")
        .read("reset_gap_mm", c.reset_gap)
        .read("correction_time_s", c.correction_time_s)
        .read("max_step_s", c.max_step_s)
        .read("restart_after_s", c.restart_after_s)
        .finish();
    Section(tables, "rig")
        .read("ball_floor_mm", c.rig.floor)
        .read("ball_ceiling_mm", c.rig.ceiling)
        .finish();
    c.model_file = MODULE_DIR / fs::u8path(model_file);  // an absolute path stays as it is
    c.camera_delay_s = delay_ms / 1000;

    for (auto [name, port] : {std::pair{"trajectory_port", c.trajectory_port},
                              {"model_port", c.model_port},
                              {"control_board_port", c.control_board_port},
                              {"gateway_port", c.gateway_port}}) {
        if (port < 0 || port > 65535)
            throw Error(format("[network] %s must be a port number, got %d", name, port));
    }
    require(c.send_rate_hz > 0, "[trajectory] send_rate_hz must be positive");
    require(c.horizon_ms > 0 && c.point_interval_ms > 0 && c.horizon_ms % c.point_interval_ms == 0,
            "[trajectory] horizon_ms must be a positive multiple of point_interval_ms");
    require(c.horizon_ms / c.point_interval_ms < 16,
            "[trajectory] a message holds at most 16 target points");
    require(c.usable_min < c.usable_max, "[limits] usable_min_mm must be below usable_max_mm");
    require(0 < c.frequency_min && c.frequency_min < c.frequency_max,
            "[limits] frequency range is invalid");
    require(c.wave_speed_max >= 0, "[limits] wave_speed_max_mm_s must not be negative");
    require(0 < c.ratio_min && c.ratio_min <= c.ratio_max,
            "[limits] rise_fall_ratio range is invalid");
    require(c.steady_share > 0 && c.centre_step_share > 0 && c.frequency_ramp_share > 0 &&
                c.steady_share + c.centre_step_share + c.frequency_ramp_share <= 1.0 + 1e-12,
            "[feasibility] shares must be positive and add up to at most 1");
    require(delay_ms >= 0 && delay_ms <= 500, "[model] camera_delay_ms must be between 0 and 500");
    require(c.correction_time_s > 0, "[ghost] correction_time_s must be positive");
    require(c.max_step_s > 0, "[ghost] max_step_s must be positive");
    require(c.rig.floor < c.rig.ceiling, "[rig] ball_floor_mm must be below ball_ceiling_mm");
    return c;
}

// --- Model file ----------------------------------------------------------------------------------

// The contract's format: every number of the model under "coefficients".
constexpr const char* ASSIST_FIELDS[] = {"", "top_power_1_pm", "top_power_2_pm", "top_power_3_pm"};

Model load_model(const fs::path& path) {
    const Json file(read_file(path));
    const JsonNode root = file.root();
    if (root["model"].text_or("") != UC_MODEL_KIND || root["version"].whole() != 1)
        throw Error(path.u8string() + " is not a model parameter file of version 1");
    const JsonNode numbers = root["coefficients"];
    Model model;
    for (const auto& field : MODEL_FIELDS)
        model.*field.value = numbers[field.name].number();
    for (int level = 1; level <= 3; ++level)
        model.assist_duty[level] = static_cast<int>(numbers[ASSIST_FIELDS[level]].number());
    model.check();
    return model;
}

void save_model(const fs::path& path, const Model& model, const std::string& source,
                const std::string& fit) {
    std::string numbers;
    for (const auto& field : MODEL_FIELDS)
        numbers += format("    \"%s\": %s,\n", field.name, show(model.*field.value).c_str());
    for (int level = 1; level <= 3; ++level) {
        numbers += format("    \"%s\": %d%s\n", ASSIST_FIELDS[level], model.assist_duty[level],
                          level < 3 ? "," : "");
    }
    write_file(path, std::string("{\n  \"model\": \"") + UC_MODEL_KIND +
                         "\",\n  \"version\": 1,\n  \"source\": \"" + source +
                         "\",\n  \"coefficients\": {\n" + numbers + "  },\n  \"fit\": " + fit +
                         "\n}\n");
}

Model load_model_or_builtin(const fs::path& path, bool& found) {
    found = false;
    if (!fs::exists(path)) {
        log("WARNING",
            "model parameter file not found: " + path.u8string() + "; using built-in values");
        return {};
    }
    try {
        Model model = load_model(path);
        found = true;
        return model;
    } catch (const Error& error) {
        log("WARNING", std::string("model parameter file not usable (") + error.what() +
                           "); using built-in values");
        return {};
    }
}

}  // namespace m4
