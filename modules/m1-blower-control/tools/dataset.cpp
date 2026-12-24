#include "dataset.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>

#include "link.hpp"
#include "plot.hpp"

namespace fs = std::filesystem;

namespace m1 {

const std::vector<int> CURVE_POWERS = [] {
    std::vector<int> out;
    for (int pm = 225; pm <= POWER_MAX_PM; pm += 75)
        out.push_back(pm);
    return out;
}();
const std::vector<int> SPINUP_PERCENT = {30, 60, 100};
const std::vector<std::pair<int, int>> STEPS = {{30, 70}, {70, 30}, {50, 60}, {60, 50}};

const std::vector<std::pair<std::string, std::string>> SUMMARIES = {
    {"speed_curve.csv", "rep,power_pm,rpm_mean,rpm_std,samples"},
    {"spinup.csv", "rep,target_pct,target_rpm,first_pulse_ms,t90_ms,settle_ms,fault"},
    {"steps.csv", "rep,from_rpm,to_rpm,overshoot_pct,settle_ms,mean_err_pct"},
    {"step_traces.csv", "rep,test,t_ms,rpm_cmd,rpm,bottom_pm,top_pm,state,height_mm"},
    {"top_levels.csv", "rep,level,top_pm,bottom_rpm,height_mm"},
    {"hover.csv", "rep,height_mm,hover_rpm,spread_pct"},
};

namespace {

// Columns of dataset.csv
enum { T_MS, TEST, RUN, CMD_RPM, TOP_LEVEL, DIRECT_PWM, RPM, BOTTOM_POWER, TOP_POWER, M1_STATE, HEIGHT, VALID };
const Row COLUMNS = split(CONTRACT_HEADER);

std::string read_text(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

void write_text_file(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
    out.close();
    if (!out)
        throw std::runtime_error("cannot write " + path.string());
}

std::string join(const Row& row, const char* separator = ",") {
    std::string out;
    for (const std::string& cell : row) {
        if (&cell != &row.front())
            out += separator;
        out += cell;
    }
    return out;
}

std::string lines_of(const Table& rows) {
    std::string out;
    for (const Row& row : rows)
        out += join(row) + '\n';
    return out;
}

bool to_number(const std::string& text, double& value) {
    if (text.empty())
        return false;
    char* end = nullptr;
    value = std::strtod(text.c_str(), &end);
    return *end == '\0' && std::isfinite(value);
}

double num(const std::string& text) {
    double value = 0;
    return to_number(text, value) ? value : std::numeric_limits<double>::quiet_NaN();
}

int integer(const std::string& text) { return static_cast<int>(std::strtol(text.c_str(), nullptr, 10)); }

std::string percent(int value) { return std::to_string(value); }

}  // namespace

// --- JSON and CSV --------------------------------------------------------------------------------

std::string json_text(const std::string& text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\')
            out += '\\';
        if (static_cast<unsigned char>(c) >= 0x20)
            out += c;
    }
    return out + '"';
}

Meta json_members(const std::string& text) {
    size_t i = 0;
    auto space = [&] {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\n' || text[i] == '\r' || text[i] == '\t'))
            ++i;
    };
    auto string_end = [&](size_t from) {  // index after the closing quote, npos if there is none
        for (size_t k = from + 1; k < text.size(); ++k) {
            if (text[k] == '\\') ++k;
            else if (text[k] == '"') return k + 1;
        }
        return std::string::npos;
    };
    Meta out;
    space();
    if (i >= text.size() || text[i++] != '{')
        return {};
    space();
    if (i < text.size() && text[i] == '}')
        return out;
    while (i < text.size()) {
        space();
        size_t end = i < text.size() && text[i] == '"' ? string_end(i) : std::string::npos;
        if (end == std::string::npos)
            return {};
        const std::string key = text.substr(i + 1, end - i - 2);
        i = end;
        space();
        if (i >= text.size() || text[i++] != ':')
            return {};
        space();
        const size_t begin = i;
        for (int depth = 0; i < text.size(); ++i) {
            const char c = text[i];
            if (c == '"') {
                end = string_end(i);
                if (end == std::string::npos)
                    return {};
                i = end - 1;
            } else if (c == '[' || c == '{') {
                ++depth;
            } else if ((c == ',' || c == '}') && depth == 0) {
                break;
            } else if (c == ']' || c == '}') {
                --depth;
            }
        }
        if (i >= text.size())
            return {};
        std::string value = text.substr(begin, i - begin);
        value.erase(value.find_last_not_of(" \n\r\t") + 1);
        if (value.empty())
            return {};
        out.push_back({key, value});
        if (text[i++] == '}')
            return out;
    }
    return {};
}

std::string member(const Meta& members, const std::string& key) {
    for (const auto& [name, value] : members)
        if (name == key)
            return value;
    return "";
}

Row split(const std::string& line, char separator) {
    Row out(1);
    for (char c : line) {
        if (c == separator) out.emplace_back();
        else out.back() += c;
    }
    return out;
}

Table read_csv(const fs::path& path) {
    Table out;
    std::istringstream in(read_text(path));
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (!line.empty())
            out.push_back(split(line));
    }
    return out;
}

// --- the folder ----------------------------------------------------------------------------------

int last_run(const fs::path& folder) {
    int last = 0;
    for (const Row& row : read_csv(folder / CONTRACT_FILE))
        if (row.size() > RUN)
            last = std::max(last, integer(row[RUN]));
    return last;
}

void write_dataset(const fs::path& folder, const Dataset& data, Meta meta, bool append) {
    fs::create_directories(folder);
    auto write = [&](const std::string& name, const std::string& header, const Table& rows) {
        const fs::path path = folder / name;
        std::string text = append && fs::exists(path) ? read_text(path) : header + '\n';
        write_text_file(path, text + lines_of(rows));
    };
    for (const auto& [name, header] : SUMMARIES) {
        const auto rows = data.summaries.find(name);
        write(name, header, rows == data.summaries.end() ? Table{} : rows->second);
    }
    write(CONTRACT_FILE, CONTRACT_HEADER, data.samples);

    if (append) {  // the new values win, the plans add up
        Meta all = json_members(read_text(folder / "meta.json"));
        for (auto& [key, value] : meta) {
            auto old = std::find_if(all.begin(), all.end(), [&k = key](const auto& m) { return m.first == k; });
            if (old == all.end())
                all.push_back({key, value});
            else if (key != "plans")
                old->second = value;
            else if (old->second != value)
                old->second = "[\"ball\", \"blower\"]";
        }
        meta = std::move(all);
    }
    std::string text = "{\n";
    for (const auto& m : meta)
        text += "  " + json_text(m.first) + ": " + m.second + (&m == &meta.back() ? "\n" : ",\n");
    write_text_file(folder / "meta.json", text + "}\n");
}

// --- checks --------------------------------------------------------------------------------------

std::vector<std::string> validate_samples(const fs::path& folder) {
    if (!fs::exists(folder / CONTRACT_FILE))
        return {CONTRACT_FILE + " missing"};
    const Table rows = read_csv(folder / CONTRACT_FILE);
    if (rows.empty() || rows[0] != COLUMNS)
        return {CONTRACT_FILE + ": header must be " + CONTRACT_HEADER};
    std::vector<std::string> errors;
    if (rows.size() == 1)
        errors.push_back(CONTRACT_FILE + ": no rows");
    std::map<int, std::pair<std::string, double>> runs;  // test and last time of every run
    for (size_t i = 1; i < rows.size() && errors.size() < 50; ++i) {
        const Row& r = rows[i];
        auto problem = [&](const std::string& text) {
            errors.push_back(CONTRACT_FILE + " row " + std::to_string(i + 1) + ": " + text);
        };
        if (r.size() != COLUMNS.size()) {
            problem(std::to_string(r.size()) + " fields");
            continue;
        }
        if (r[TEST].empty())
            problem("test empty");
        for (size_t c = 0; c < r.size(); ++c) {
            if (c == TEST || (r[c].empty() && (c == HEIGHT || c == DIRECT_PWM || c == CMD_RPM)))
                continue;
            double value;
            if (!to_number(r[c], value) || (c != HEIGHT && value != std::floor(value)))
                problem(COLUMNS[c] + " bad value '" + r[c] + "'");
        }
        if (r[TOP_LEVEL].size() != 1 || r[TOP_LEVEL][0] < '0' || r[TOP_LEVEL][0] >= '0' + TOP_LEVELS)
            problem("top_level must be 0..3");
        const auto [run, first] = runs.insert({integer(r[RUN]), {r[TEST], num(r[T_MS])}});
        if (run->second.first != r[TEST])
            problem("run " + r[RUN] + " mixes tests '" + run->second.first + "' and '" + r[TEST] + "'");
        if (num(r[T_MS]) < run->second.second)
            problem("t_ms goes backwards");
        run->second.second = num(r[T_MS]);
        if (r[CMD_RPM].empty() == r[DIRECT_PWM].empty())
            problem("exactly one of cmd_rpm and direct_pwm_pm must be set");
        if (r[HEIGHT].empty() != (r[VALID] == "0"))
            problem("height_mm and height_valid disagree");
    }
    return errors;
}

std::vector<std::string> validate(const fs::path& folder) {
    if (!fs::exists(folder / "meta.json"))
        return {"meta.json missing"};
    std::vector<std::string> errors;
    const Meta meta = json_members(read_text(folder / "meta.json"));
    if (member(meta, "format") != json_text(FORMAT_VERSION))
        errors.push_back("meta.json: format " + member(meta, "format") + ", expected " + json_text(FORMAT_VERSION));
    const std::string plans = member(meta, "plans");
    const bool top_blower = member(meta, "top_blower") != "false";
    for (const std::string& e : validate_samples(folder))
        errors.push_back(e);
    std::map<std::string, Table> data;
    for (const auto& [name, header] : SUMMARIES) {
        if (!fs::exists(folder / name)) {
            errors.push_back(name + " missing");
            continue;
        }
        Table rows = read_csv(folder / name);
        const Row columns = split(header);
        if (rows.empty() || rows[0] != columns) {
            errors.push_back(name + ": header must be " + header);
            continue;
        }
        for (size_t i = 1; i < rows.size(); ++i)
            if (rows[i].size() != columns.size())
                errors.push_back(name + " row " + std::to_string(i + 1) + ": " + std::to_string(rows[i].size()) +
                                 " fields, expected " + std::to_string(columns.size()));
        rows.erase(rows.begin());
        data[name] = std::move(rows);
    }
    if (!errors.empty())
        return errors;

    std::set<std::string> tests;
    for (const Row& r : read_csv(folder / CONTRACT_FILE))
        tests.insert(r[TEST]);
    auto need = [&](std::initializer_list<const char*> names) {
        for (const char* name : names)
            if (!tests.count(name))
                errors.push_back(CONTRACT_FILE + ": no " + name + " run");
    };
    auto check_repetitions = [&](const std::string& name) {
        std::set<int> found;
        for (const Row& r : data[name])
            found.insert(integer(r[0]));
        if (found.size() != REPEATS || *found.begin() != 1 || *found.rbegin() != REPEATS)
            errors.push_back(name + ": repetitions 1.." + std::to_string(REPEATS) + " expected");
    };
    if (plans.find("\"ball\"") != std::string::npos) {
        check_repetitions("hover.csv");
        need({"hover", "ball_step"});
        if (top_blower)
            need({"top_assist"});
    }
    if (!plans.empty() && plans.find("\"blower\"") == std::string::npos)
        return errors;
    need({"speed_curve", "speed_sweep", "spin_up", "speed_step"});
    for (const char* name : {"speed_curve.csv", "spinup.csv", "steps.csv"})
        check_repetitions(name);
    if (top_blower) {
        need({"top_levels"});
        check_repetitions("top_levels.csv");
    }

    for (int rep = 1; rep <= REPEATS; ++rep) {
        const std::string which = " rep " + std::to_string(rep) + ": ";
        auto rows_of = [&](const char* name) {
            Table out;
            for (const Row& r : data[name])
                if (integer(r[0]) == rep)
                    out.push_back(r);
            return out;
        };
        auto column = [](const Table& rows, size_t c) {
            std::vector<int> out;
            for (const Row& r : rows)
                out.push_back(integer(r[c]));
            std::sort(out.begin(), out.end());
            return out;
        };
        const Table curve = rows_of("speed_curve.csv");
        if (column(curve, 1) != CURVE_POWERS)
            errors.push_back("speed_curve.csv" + which + "wrong powers");
        for (size_t i = 0; i < curve.size(); ++i) {
            const double rpm = num(curve[i][2]);
            if (i && rpm < num(curve[i - 1][2]))
                errors.push_back("speed_curve.csv" + which + "speed not increasing with power");
            if (!(rpm >= 0 && rpm <= 1.5 * RPM_MAX))  // a sanity bound, not a limit
                errors.push_back("speed_curve.csv" + which + "speed out of range");
        }
        const Table spin = rows_of("spinup.csv");
        if (column(spin, 1) != SPINUP_PERCENT)
            errors.push_back("spinup.csv" + which + "wrong targets");
        for (const Row& r : spin) {
            if (r[3].empty())
                errors.push_back("spinup.csv" + which + r[1] + " %: the blower never turned");
            if (r[4].empty() && r[6] == "none")
                errors.push_back("spinup.csv" + which + r[1] + " %: no t90 and no reason");
        }
        if (rows_of("steps.csv").size() != STEPS.size())
            errors.push_back("steps.csv" + which + std::to_string(STEPS.size()) + " steps expected");
        if (!top_blower)
            continue;
        const std::vector<int> levels = column(rows_of("top_levels.csv"), 1);
        if (levels.size() != TOP_LEVELS || levels.front() != 0 || levels.back() != TOP_LEVELS - 1)
            errors.push_back("top_levels.csv" + which + "levels 0..3 expected");
    }
    if (data["step_traces.csv"].empty())
        errors.push_back("step_traces.csv: empty");
    return errors;
}

// --- plots ---------------------------------------------------------------------------------------

std::vector<std::string> write_plots(const fs::path& folder) {
    static const char* const COLORS[] = {"#1f77b4", "#ff7f0e", "#2ca02c"};
    std::vector<std::string> made;
    auto save = [&](const std::string& name, const std::vector<Panel>& panels, int w, int h, bool row = false) {
        write_svg(folder / name, "", panels, w, h, row);
        made.push_back(name);
    };

    std::map<int, Curve> balls;
    for (const Row& r : read_csv(folder / CONTRACT_FILE)) {
        if (r.size() != COLUMNS.size() || (r[TEST] != "ball_step" && r[TEST] != "top_assist"))
            continue;
        Curve& c = balls[integer(r[RUN])];
        c.color = r[TEST] == "ball_step" ? COLORS[0] : COLORS[2];
        c.x.push_back(num(r[T_MS]) / 1000);
        c.y.push_back(num(r[HEIGHT]));
    }
    if (!balls.empty()) {
        Panel p{"ball plan: ball_step (blue), top_assist (green)", "s from the start of the run", "ball height, mm"};
        for (auto& ball : balls)
            p.curves.push_back(std::move(ball.second));
        save("ball_runs.svg", {p}, 880, 440);
    }

    const Table curve = read_csv(folder / "speed_curve.csv");
    if (curve.size() < 2)
        return made;
    Panel speed{"speed curve (bench mode)", "bottom power, %", "speed, rpm"};
    for (int rep = 1; rep <= REPEATS; ++rep) {
        Curve c;
        c.color = COLORS[rep - 1];
        c.label = "rep " + std::to_string(rep);
        c.dots = true;
        for (const Row& r : curve) {
            if (integer(r[0]) == rep) {
                c.x.push_back(num(r[1]) / 10);
                c.y.push_back(num(r[2]));
            }
        }
        speed.curves.push_back(c);
    }
    save("speed_curve.svg", {speed}, 660, 440);

    const Table traces = read_csv(folder / "step_traces.csv");
    auto trace = [&](const std::string& test, int rep, const char* color, const std::string& label) {
        Curve c;
        c.color = color;
        c.label = label;
        double t0 = 0;
        for (const Row& r : traces) {
            if (r[1] != test || integer(r[0]) != rep)
                continue;
            if (c.x.empty())
                t0 = num(r[2]);
            c.x.push_back(num(r[2]) - t0);
            c.y.push_back(num(r[4]));
        }
        return c;
    };
    std::vector<Panel> steps;
    for (const auto& [from, to] : STEPS) {
        Panel p{"step " + percent(from) + " -> " + percent(to) + " %", "ms", steps.empty() ? "rpm" : ""};
        for (int rep = 1; rep <= REPEATS; ++rep)
            p.curves.push_back(trace("step_" + percent(from) + "_" + percent(to), rep, COLORS[rep - 1],
                                     steps.empty() ? "rep " + std::to_string(rep) : ""));
        const double goal = RPM_MAX * to / 100.0;
        Curve line;
        line.x = {0, p.curves[0].x.empty() ? 1 : p.curves[0].x.back()};
        line.y = {goal, goal};
        line.color = "#888888";
        line.dashed = true;
        p.curves.push_back(line);
        steps.push_back(p);
    }
    save("steps.svg", steps, 1400, 360, true);

    Panel spin{"spin-up from standstill (rep 1)", "ms after enable", "rpm"};
    for (size_t i = 0; i < SPINUP_PERCENT.size(); ++i)
        spin.curves.push_back(trace("spinup_" + percent(SPINUP_PERCENT[i]), 1, COLORS[i],
                                    percent(SPINUP_PERCENT[i]) + " %"));
    save("spinup.svg", {spin}, 660, 440);
    return made;
}

}  // namespace m1
