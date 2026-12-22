// Bench tests with the real camera (level B). They use the same settings, camera profile and
// processing as the program, and write reports/generated/bench_<test>_<system>_<time>.md.
#include <algorithm>
#include <cstdio>
#include <iostream>

#include "tools.hpp"

namespace m2 {

namespace {

void report(const std::string& name, const std::string& text) {
    std::printf("\n%s", text.c_str());
    const fs::path file = module_path("reports/generated/bench_" + name + "_" + system_name() +
                                      "_" + time_stamp() + ".md");
    write_file(file, text);
    std::printf("\nreport: %s\n", file.string().c_str());
}

const char* verdict(bool ok) {
    return ok ? "PASS" : "FAIL";
}

}  // namespace

int bench_fps(const Config& c, double seconds) {
    CameraSource camera(c);
    std::printf("%smeasuring for %.0f s ...\n", camera.summary().c_str(), seconds);
    VisionCore core(c, Calibration::load(c.calibration_file));
    std::vector<double> times, processing;
    const double end = now_s() + seconds;
    while (now_s() < end && !interrupted) {
        const std::optional<Frame> f = camera.read();
        if (!f)
            break;
        times.push_back(f->t_s);
        const double start = now_s();
        core.process(*f);
        processing.push_back((now_s() - start) * 1000);
    }
    if (times.size() < 2 || times.back() - times.front() < 2) {
        std::printf("too few pictures for a result\n");
        return 1;
    }
    const double span = times.back() - times.front(),
                 average = static_cast<double>(times.size() - 1) / span;
    std::vector<int> per_second(static_cast<size_t>(span), 0);  // whole seconds only
    double longest = 0;
    for (size_t i = 0; i < times.size(); ++i) {
        if (const size_t s = static_cast<size_t>(times[i] - times[0]); s < per_second.size())
            ++per_second[s];
        if (i)
            longest = std::max(longest, times[i] - times[i - 1]);
    }
    const int worst = *std::min_element(per_second.begin(), per_second.end());
    const bool ok = average >= 60 && worst >= 55;
    std::string text = format("# M2 bench T2.1: frame rate, %.0f s\n\n", seconds);
    text += format("- Average %.2f fps (>= 60), fewest pictures in one second %d (>= 55): **%s**\n",
                   average, worst, verdict(ok));
    text += format("- Longest time between two pictures: %.1f ms\n", longest * 1000);
    text +=
        format("- Processing time: 95th percentile %.2f ms, longest %.2f ms\n",
               percentile(processing, 95), *std::max_element(processing.begin(), processing.end()));
    text += format("- Pictures: %d\n", static_cast<int>(times.size()));
    for (const auto& [reason, count] : core.invalid_reasons())
        text += format("  - raw height invalid, %s: %d\n", reason.c_str(), count);
    text += "- Camera delay (LED test): not measured by this tool.\n\n```\n" + camera.summary() +
            "```\n";
    report("fps", text);
    return ok ? 0 : 1;
}

namespace {

// Asks for the true height again and again, measures it for two seconds, and checks the error.
int compare_heights(const Config& c, const std::string& name, const std::string& title,
                    const std::string& question, size_t wanted, double limit_mm, bool hand) {
    const std::optional<Calibration> calibration = Calibration::load(c.calibration_file);
    if (!calibration) {
        std::printf("no calibration yet: run `m2 calibrate` first\n");
        return 1;
    }
    CameraSource camera(c);
    std::printf("%s", camera.summary().c_str());
    VisionCore core(c, calibration);
    core.set_hand_mode(hand);
    std::string rows, line;
    size_t count = 0;
    bool ok = true;
    while (!interrupted) {
        std::printf("%s in mm (empty = done)? ", question.c_str());
        std::fflush(stdout);
        if (!std::getline(std::cin, line) || line.empty())
            break;
        const double truth = std::atof(line.c_str());
        std::vector<double> values;
        std::string reason;
        const double start = now_s();
        while (now_s() - start < 2.5) {
            const std::optional<Frame> f = camera.read();
            if (!f)
                break;
            const Measurement m = core.measure(*f);
            if (now_s() - start < 0.5)  // pictures that waited while the question was open
                continue;
            if (hand ? m.hand.valid : m.raw_valid)
                values.push_back(hand ? m.hand.height_mm : m.raw_mm);
            else
                reason = hand ? m.hand.reason : m.reason;
        }
        const double got = median(values);
        ok = ok && std::fabs(got - truth) <= limit_mm;  // false when nothing was measured
        ++count;
        std::printf("  measured %.1f mm (%d valid pictures), error %+.1f mm %s\n", got,
                    static_cast<int>(values.size()), got - truth,
                    reason.empty() ? "" : ("- some invalid: " + reason).c_str());
        rows += format("| %.0f | %.1f | %+.1f | %d |\n", truth, got, got - truth,
                       static_cast<int>(values.size()));
    }
    ok = ok && count >= wanted;
    report(name,
           "# " + title +
               "\n\n| Height mm | Measured mm | Error mm | Pictures |\n|---|---|---|---|\n" + rows +
               format("\n%d heights, at least %d wanted, each within %g mm: **%s**\n",
                      static_cast<int>(count), static_cast<int>(wanted), limit_mm, verdict(ok)));
    return ok ? 0 : 1;
}

}  // namespace

int bench_rod(const Config& c) {
    return compare_heights(c, "rod", "M2 bench T2.3: calibration rod",
                           "ball on the rod at which height", 10, 10, false);
}

int bench_hand(const Config& c, double) {
    return compare_heights(c, "hand", "M2 bench: height of a hand beside the tube",
                           "middle of the hand at which height", 5, 30, true);
}

}  // namespace m2
