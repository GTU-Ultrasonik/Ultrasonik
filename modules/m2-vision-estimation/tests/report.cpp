#include "report.hpp"

#include <cstdio>
#include <map>
#include <opencv2/core/utility.hpp>
#include <opencv2/imgcodecs.hpp>

namespace m2test {

using namespace m2;

namespace {

struct Skipped {
    std::string why;
};
struct Row {
    std::string requirement, test, what, limit, value;
    bool ok;
};
struct Result {
    const Test* test;
    std::string status, message;
};

const std::vector<std::pair<std::string, std::string>> REQUIREMENTS = {
    {"R2.1", "At least 60 fps with manual exposure; camera delay measured"},
    {"R2.2", "Every frame processed in time; only the newest frame used"},
    {"R2.3", "Heights accurate on the rig (calibration rod, 10 mm)"},
    {"R2.4", "Heights accurate on a moving ball (< 5 mm RMS)"},
    {"R2.5", "Filtered height much smoother than raw (< half the spread)"},
    {"R2.6", "Robust to light, glare and the LED display"},
    {"R2.7", "Physically impossible readings always rejected"},
    {"R2.8", "Short gaps bridged, long gaps reported"},
    {"R2.9", "Moved camera, no ball or low frame rate -> invalid"},
    {"R2.10", "Camera delay compensated (lag < 15 ms)"},
    {"R2.11", "Settings change live and are confirmed (ack < 200 ms)"},
    {"R2.12", "A failure never sends wrong data; restart < 2 s"},
    {"R2.13", "Runs alone; settings, profiles, serial output"},
    {"Contract", "Messages are byte for byte those of the shared contract"},
    {"Bench", "The LED test finds a known delay (simulated camera and LED board)"},
    {"Hand", "Hand mode: the ball goes to the height of a hand beside the tube"},
};
const std::map<std::string, std::string> NEEDS_CAMERA = {
    {"R2.1", "`m2 bench fps`, `m2 bench delay`"}, {"R2.3", "`m2 bench rod`"}};

std::vector<Test>& tests() {
    static std::vector<Test> all;
    return all;
}
std::vector<Row> rows;
std::vector<std::string> plots, problems;
const Test* current = nullptr;

fs::path folder() {
    return module_path("reports/generated");
}

}  // namespace

void add(const std::string& requirement, const std::string& name, std::function<void()> body) {
    tests().push_back({requirement, name, std::move(body)});
}

void check(bool ok, const std::string& what) {
    if (!ok)
        problems.push_back(what);
}

void skip(const std::string& why) {
    throw Skipped{why};
}

void measured(const std::string& what, double value, const char* op, double limit,
              const std::string& unit) {
    const std::string o = op;
    const bool ok = o == "<"    ? value < limit
                    : o == "<=" ? value <= limit
                    : o == ">"  ? value > limit
                    : o == ">=" ? value >= limit
                                : value == limit;
    rows.push_back({current->requirement, current->name, what,
                    format("%s %g %s", op, limit, unit.c_str()),
                    format("%.4g %s", value, unit.c_str()), ok});
    check(ok, format("%s: %.4g, wanted %s %g %s", what.c_str(), value, op, limit, unit.c_str()));
}

void plot(const std::string& name, const std::string& title, const std::vector<double>& t,
          const std::vector<Series>& series) {
    cv::Mat image(420, 1000, CV_8UC3, cv::Scalar::all(255));
    draw_chart(image, {0, 6, 1000, 410}, title + " (synthetic video)", t, series);
    fs::create_directories(folder() / "plots");
    cv::imwrite((folder() / "plots" / (name + ".png")).string(), image);
    plots.push_back(name);
}

int run_all(const std::string& only) {
    std::vector<Result> results;
    int failed = 0;
    const double start = now_s();
    for (const Test& test : tests()) {
        if (!only.empty() && test.requirement != only)
            continue;
        current = &test;
        problems.clear();
        Result r{&test, "PASS", ""};
        const double begin = now_s();
        try {
            test.body();
        } catch (const Skipped& s) {
            r.status = "SKIP";
            r.message = s.why;
        } catch (const std::exception& error) {
            problems.push_back(error.what());
        }
        if (!problems.empty()) {
            r.status = "FAIL";
            r.message = problems[0];
            ++failed;
        }
        std::printf("%-4s  %-8s  %-60s %5.1f s  %s\n", r.status.c_str(), test.requirement.c_str(),
                    test.name.c_str(), now_s() - begin, r.message.c_str());
        for (size_t i = 1; i < problems.size() && i < 5; ++i)
            std::printf("      %s\n", problems[i].c_str());
        std::fflush(stdout);
        results.push_back(r);
    }

    int passed = 0, skipped = 0;
    for (const Result& r : results)
        (r.status == "PASS"   ? passed
         : r.status == "SKIP" ? skipped
                              : failed) += r.status == "FAIL" ? 0 : 1;
    std::string text = "# M2 test report\n\n";
    text += format("- %s, %s, OpenCV %s, C++17\n", time_stamp().c_str(), system_name().c_str(),
                   CV_VERSION);
    text += format("- **%d passed, %d failed, %d skipped** in %.0f s\n", passed, failed, skipped,
                   now_s() - start);
    text +=
        "- Everything here runs on synthetic videos (level S). Nothing was measured with the real "
        "camera.\n\n";
    text += "| Requirement | | Result |\n|---|---|---|\n";
    for (const auto& [id, what] : REQUIREMENTS) {
        std::string state = "no test ran";
        if (const auto bench = NEEDS_CAMERA.find(id); bench != NEEDS_CAMERA.end())
            state = "not run here, needs the camera: " + bench->second;
        bool any = false, bad = false;
        for (const Result& r : results)
            if (r.test->requirement == id && r.status != "SKIP") {
                any = true;
                bad = bad || r.status == "FAIL";
            }
        if (any)
            state = bad ? "**FAIL**" : "pass";
        text += "| " + id + " | " + what + " | " + state + " |\n";
    }
    text +=
        "\n## Measured values\n\n| Requirement | Measured | Value | Limit | "
        "|\n|---|---|---|---|---|\n";
    for (const Row& r : rows)
        text += "| " + r.requirement + " | " + r.what + " | " + r.value + " | " + r.limit + " | " +
                (r.ok ? "ok" : "**FAIL**") + " |\n";
    text += "\n## Tests\n\n| Requirement | Test | Result | |\n|---|---|---|---|\n";
    for (const Result& r : results)
        text += "| " + r.test->requirement + " | " + r.test->name + " | " + r.status + " | " +
                r.message + " |\n";
    text += "\n## Plots\n\n";
    for (const std::string& name : plots)
        text += "![" + name + "](plots/" + name + ".png)\n\n";
    write_file(folder() / "test_report.md", text);
    std::printf("\n%d passed, %d failed, %d skipped; report: %s\n", passed, failed, skipped,
                (folder() / "test_report.md").string().c_str());
    return failed ? 1 : 0;
}

}  // namespace m2test
