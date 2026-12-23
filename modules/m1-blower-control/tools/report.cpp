// m1 report: the module's evidence (R1.13). Runs the test programs, compares the measured values with their limits,
// draws the demo sequence and a characterization dataset, and writes everything into one Markdown file.
//
// Everything here is S level on the simulated blower; B and R tests are listed as not run.
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

#include "characterize.hpp"
#include "cli.hpp"
#include "plot.hpp"
#include "sim_ball.hpp"

#ifdef _WIN32
#define popen _popen
#define pclose _pclose
#endif

namespace fs = std::filesystem;

namespace m1 {

namespace {

struct Requirement {
    const char *id, *level, *text, *not_run;  // not_run: the part that needs hardware, although the level is S
};
const Requirement REQUIREMENTS[] = {
    {"R1.1", "S", "Speed loop reaches a new speed within 500 ms, overshoot < 15 %", ""},
    {"R1.2", "B", "Real blower reaches and holds the commanded speed", ""},
    {"R1.3", "B", "Speed measured within 2 %, 0 rpm within 200 ms (pulse generator)", ""},
    {"R1.4", "S", "Without valid commands the outputs turn off within 100 ms", "(d) supply cut-off with the driver board"},
    {"R1.5", "B", "A hung M1 is caught by the hardware watchdog within 250 ms", ""},
    {"R1.6", "S", "Limits never exceeded, whatever the command", ""},
    {"R1.7", "S", "Corrupted frames never acted on", ""},
    {"R1.8", "S", "Blower fault detected, reported, latched; safe start", "(e) start-up time on a real blower"},
    {"R1.9", "S", "E-stop reported within 20 ms and blocks restart", ""},
    {"R1.10", "S", "fan_state at 100 Hz, no gap > 25 ms; top level within one period", ""},
    {"R1.11", "S", "Tool runs a test plan unattended and writes a valid dataset", ""},
    {"R1.12", "R", "Rig measurements repeatable, dataset complete", ""},
    {"R1.13", "S", "Runs alone on Windows and Linux", ""},
};

struct Case {
    std::string program, name, result, message;
};

// Runs a command and returns its output; `code` gets the exit code.
std::string output_of(const std::string& command, int& code) {
    std::fflush(stdout);
    FILE* pipe = popen(command.c_str(), "r");
    if (!pipe) {
        code = -1;
        return "";
    }
    std::string out;
    char buffer[4096];
    for (size_t n; (n = fread(buffer, 1, sizeof buffer, pipe)) > 0;)
        out.append(buffer, n);
    code = pclose(pipe);
    return out;
}

// Unity prints one line per test: FILE:LINE:NAME:PASS, :FAIL: MESSAGE or :IGNORE: MESSAGE
std::vector<Case> cases_of(const std::string& program, const std::string& output) {
    std::vector<Case> out;
    std::istringstream in(output);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        for (const char* result : {"PASS", "FAIL", "IGNORE"}) {
            const size_t at = line.find(std::string(":") + result);
            const size_t before = at == std::string::npos ? at : line.rfind(':', at - 1);
            if (before == std::string::npos || line.compare(before + 1, 5, "test_") != 0)
                continue;
            const size_t rest = at + 1 + std::string(result).size();
            std::string message = rest + 2 < line.size() ? line.substr(rest + 2) : "";
            std::replace(message.begin(), message.end(), '|', '/');
            out.push_back({program, line.substr(before + 1, at - before - 1), result, message});
            break;
        }
    }
    return out;
}

std::string requirement_of(const std::string& test) {  // test_R1_8b_... -> R1.8
    if (test.compare(0, 8, "test_R1_") != 0)
        return "";
    return "R1." + std::to_string(std::atoi(test.c_str() + 8));
}

std::string first_line(const std::string& text) { return text.substr(0, text.find_first_of("\r\n")); }

std::string commit() {
    int code = 0;
    const std::string git = "git -C \"" + module_folder().string() + "\" ";
#ifdef _WIN32
    const std::string silent = " 2>NUL";
#else
    const std::string silent = " 2>/dev/null";
#endif
    const std::string sha = first_line(output_of(git + "rev-parse --short HEAD" + silent, code));
    if (sha.empty())
        return "unknown";
    const bool changed = !output_of(git + "status --porcelain -- ." + silent, code).empty();
    return sha + (changed ? " + uncommitted changes" : "");
}

// The demo sequence on the virtual board: steps, link loss, fault, E-stop.
void timeline(const fs::path& path) {
    Curve wanted, rpm, power, state;
    std::vector<std::pair<double, std::string>> marks;
    VirtualBoard board;
    M3Player m3(board, [&](const Command& c, const FanState& s) {
        for (Curve* curve : {&wanted, &rpm, &power, &state})
            curve->x.push_back(s.t_s);
        wanted.y.push_back(c.flags & CT_FCMD_ENABLE ? c.rpm : 0);
        rpm.y.push_back(s.rpm);
        power.y.push_back(s.bottom_pm / 10.0);
        state.y.push_back(s.state);
    });
    auto mark = [&](const char* text) { marks.push_back({m3.last().t_s, text}); };
    m3.rearm();
    mark("steps");
    for (int speed : {1800, 4200, 3000, 1800})
        m3.hold(speed, 1.2);
    mark("link loss");
    m3.silent(0.4);
    m3.hold(3000, 0.4);
    m3.rearm();
    m3.hold(3000, 1.0);
    mark("speed signal cut");
    m3.set_sim(CT_SIM_NO_SIGNAL);
    m3.hold(3000, 0.6);
    m3.set_sim(0);
    m3.rearm();
    m3.hold(3000, 1.0);
    mark("E-stop");
    m3.set_sim(CT_SIM_ESTOP);
    m3.hold(3000, 0.4);
    m3.set_sim(0);
    m3.hold(3000, 0.3);
    m3.rearm();
    m3.hold(3000, 1.0);

    wanted.color = "#888888", wanted.label = "commanded (enable set)", wanted.dashed = true;
    rpm.color = "#1f77b4", rpm.label = "measured";
    power.color = "#ff7f0e";
    state.color = "#d62728", state.steps = true;
    Panel speeds{"", "", "rpm", {wanted, rpm}, marks}, powers{"", "", "power, %", {power}},
        states{"", "board time, s", "", {state}};
    for (const auto& m : marks) {
        powers.marks.push_back({m.first, ""});
        states.marks.push_back({m.first, ""});
    }
    for (int i = 0; i < 5; ++i)
        states.y_names.push_back({i, state_name(i)});
    speeds.weight = 2.4;
    write_svg(path, "M1 demo sequence on the virtual board (simulated blower)", {speeds, powers, states}, 1200, 760);
}

bool within(double value, const std::string& op, double limit) {
    return op == "<" ? value < limit : op == "<=" ? value <= limit : op == ">=" ? value >= limit : value == limit;
}

}  // namespace

int report_command(const std::vector<std::string>& args) {
    const Options options(args, {"--tests"}, {"--firmware"});
    const std::string stamp = time_stamp();
    std::string system = system_name();
    std::transform(system.begin(), system.end(), system.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const fs::path folder = generated_folder(), plots = folder / "plots";
    fs::create_directories(plots);

    // 1. firmware
    std::string firmware = "not part of this run (CI builds it; m1 report --firmware)";
    bool ok = true;
    if (options.has("--firmware")) {
        const std::string command = "pio run -d \"" + module_folder().string() + "\" -e esp32 -e esp32_simblower";
        std::printf("$ %s\n", command.c_str());
        std::fflush(stdout);
        ok = std::system(command.c_str()) == 0;
        firmware = ok ? "PASS" : "FAIL";
    }

    // 2. the test programs; they append their measured values to the file named by M1_METRICS_FILE
    const fs::path metrics = folder / ("metrics_" + system + ".jsonl");
    fs::remove(metrics);  // never report a stale run
#ifdef _WIN32
    _putenv_s("M1_METRICS_FILE", metrics.string().c_str());
#else
    setenv("M1_METRICS_FILE", metrics.string().c_str(), 1);
#endif
    std::vector<Case> cases;
    for (const std::string& program : split(M1_TEST_PROGRAMS)) {
#ifdef _WIN32
        const fs::path path = (fs::path(options.get("--tests", M1_TEST_FOLDER)) / (program + ".exe")).make_preferred();
#else
        const fs::path path = fs::path(options.get("--tests", M1_TEST_FOLDER)) / program;
#endif
        int code = 0;
        auto found = cases_of(program, output_of("\"" + path.string() + "\"", code));
        const bool any_fail = std::any_of(found.begin(), found.end(), [](const Case& c) { return c.result == "FAIL"; });
        if (found.empty() || (code != 0 && !any_fail))
            found.push_back({program, "(the program)", "FAIL", "did not run to its end"});
        std::printf("%-18s %d tests%s\n", program.c_str(), static_cast<int>(found.size()),
                    code != 0 || any_fail ? ", FAIL" : "");
        cases.insert(cases.end(), found.begin(), found.end());
    }
    const bool tests_ok = std::none_of(cases.begin(), cases.end(), [](const Case& c) { return c.result == "FAIL"; });
    ok = ok && tests_ok;

    // 3. plots: the demo sequence and a dataset with both plans
    timeline(plots / ("timeline_" + system + ".svg"));
    const fs::path dataset = folder / ("dataset_test_" + system);
    fs::remove_all(dataset);
    const Meta meta = {{"format", json_text(FORMAT_VERSION)}, {"created", json_text(stamp)},
                       {"link", json_text("virtual board")}, {"blower", json_text("simulated")},
                       {"system", json_text(system_name())}};
    auto with = [&](const char* plan, const char* hover) {
        Meta out = meta;
        out.push_back({"plans", "[" + json_text(plan) + "]"});
        out.push_back({"hover", json_text(hover)});
        return out;
    };
    const auto quiet = [](const std::string&) {};
    {
        VirtualBoard board;
        Characterizer run(board, nullptr, quiet);
        run.run_blower();
        write_dataset(dataset, run.data(), with("blower", "not measured"), false);
    }
    {
        VirtualBoard board;
        SimBall ball;
        Characterizer run(board, &ball, quiet, last_run(dataset) + 1);
        run.run_ball();
        write_dataset(dataset, run.data(), with("ball", "measured (simulated ball)"), true);
    }
    const auto problems = validate(dataset);
    ok = ok && problems.empty();
    std::vector<std::string> pictures = {"timeline_" + system + ".svg"};
    for (const std::string& name : write_plots(dataset)) {
        const std::string copy = fs::path(name).stem().string() + "_" + system + ".svg";
        fs::copy_file(dataset / name, plots / copy, fs::copy_options::overwrite_existing);
        pictures.push_back(copy);
    }

    // 4. the measured values
    std::ostringstream values;
    std::ifstream in(metrics);
    std::map<std::pair<int, std::string>, std::string> rows;  // by requirement and text
    for (std::string line; std::getline(in, line);) {
        const Meta m = json_members(line);
        auto word = [&](const char* key) {
            const std::string text = member(m, key);
            return text.size() >= 2 ? text.substr(1, text.size() - 2) : "";
        };
        if (m.empty())
            continue;
        const double value = std::atof(member(m, "value").c_str()), limit = std::atof(member(m, "limit").c_str());
        const bool pass = within(value, word("op"), limit);
        ok = ok && pass;
        std::ostringstream row;
        row << "| " << word("req") << " | " << word("what") << " | " << number(value) << ' ' << word("unit") << " | "
            << word("op") << ' ' << number(limit) << " | " << (pass ? "PASS" : "FAIL") << " |\n";
        rows[{std::atoi(word("req").c_str() + 3), word("what")}] = row.str();
    }
    for (const auto& row : rows)
        values << row.second;

    // 5. the report
    const fs::path path = folder / ("report_" + system + "_" + stamp + ".md");
    std::ofstream out(path, std::ios::binary);
    out << "# M1 test report - " << stamp << "\n\n"
        << "- Commit: " << commit() << "\n"
        << "- System: " << system_name() << ", compiler: " << M1_COMPILER << "\n"
        << "- Level: S (the core against the simulated blower, the tools against the virtual board). B and R tests need "
           "the driver board, blowers and the rig and are not part of this run.\n"
        << "- Firmware build (esp32, esp32_simblower): " << firmware << "\n"
        << "- Tests: " << (tests_ok ? "PASS" : "FAIL") << " (" << cases.size() << ")\n\n"
        << "| Req | Level | Requirement | Tests | Result |\n|---|---|---|---|---|\n";
    for (const Requirement& r : REQUIREMENTS) {
        int count = 0, failed = 0;
        for (const Case& c : cases) {
            if (requirement_of(c.name) == r.id) {
                ++count;
                failed += c.result == "FAIL";
            }
        }
        const std::string level = r.level;
        std::string result = failed ? "FAIL" : "PASS";
        if (!count)
            result = level == "B" ? "not run (bench: hardware)" : level == "R" ? "not run (rig)" : "not run";
        else if (level != "S")
            result += " (S part only; bench test not run)";
        else if (*r.not_run)
            result += std::string("; ") + r.not_run + ": not run (bench)";
        out << "| " << r.id << " | " << level << " | " << r.text << " | " << count << " | " << result << " |\n";
    }
    out << "\n## Measured against the limits\n\n| Req | Measured | Value | Limit | Result |\n|---|---|---|---|---|\n"
        << values.str() << "\n## Plots\n\n";
    for (const std::string& name : pictures)
        out << "![" << name << "](plots/" << name << ")\n";
    out << "\nCharacterization dataset of this run: dataset_test_" << system << "/ ("
        << (problems.empty() ? "valid" : "INVALID: " + problems[0])
        << ", 3 repetitions; dataset.csv in the shared contract's format; the ball plan ran on a simulated ball).\n"
        << "\n## All test cases\n\n| Program | Test | Result | Message |\n|---|---|---|---|\n";
    for (const Case& c : cases)
        out << "| " << c.program << " | " << c.name << " | " << c.result << " | " << c.message << " |\n";
    out.close();
    std::printf("\nreport: %s\n%s\n", path.string().c_str(), ok ? "PASS" : "FAIL");
    return ok && out ? 0 : 1;
}

}  // namespace m1
