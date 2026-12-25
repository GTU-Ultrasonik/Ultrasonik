// Bench tests with the real camera (level B). They use the same settings, camera profile and
// processing as the program, and write reports/generated/bench_<test>_<system>_<time>.md.
#include <algorithm>
#include <cstdio>
#include <iostream>
#include <map>

#include "delay.hpp"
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
    text += "- Camera delay: measured by `m2 bench delay`.\n\n```\n" + camera.summary() + "```\n";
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

int bench_delay(const Config& c, const std::string& port, int repetitions) {
    constexpr int PHASES = 8;
    LedBoard board(port);
    CameraSource camera(c);
    std::printf("%slooking for the LED ...\n", camera.summary().c_str());
    std::fflush(stdout);
    const DelayResult r = measure_delay(
        camera, [&](bool on) { return board.set(on); }, repetitions, PHASES,
        [&](int n, double ms) {
            std::printf("  %2d of %d: %.1f ms\n", n, repetitions, ms);
            std::fflush(stdout);
        });
    board.set(false);
    const Band& strip = c.geometry.ball_strip;
    const bool on_tube = r.led.y > strip.y0 - 40 && r.led.y < strip.y1 + 40;
    const bool ok = repetitions >= 20 && r.largest_deviation_ms <= 5 && on_tube && r.missed == 0;
    std::string text = format("# M2 bench T2.1: camera delay, %d repetitions\n\n", repetitions);
    text += format(
        "- **Camera delay %.1f ms**, largest deviation of one repetition %.1f ms (<= 5): **%s**\n",
        r.mean_ms, r.largest_deviation_ms, verdict(ok));
    text += format(
        "- Each repetition: LED switched on and off at %d moments between two pictures; missed: "
        "%d\n",
        PHASES, r.missed);
    text += format("- LED at column %d, row %d, %.0f grey levels brighter when on%s\n", r.led.x,
                   r.led.y, r.contrast,
                   on_tube ? ""
                           : "; **not where the tube is**: put it into the green box, the rows are "
                             "read one after the other");
    text += format("- Time between two pictures %.2f ms; slowest answer of the LED board %.1f ms\n",
                   r.period_ms, board.slowest_answer_s() * 1000);
    text += "- Repetitions, ms:";
    for (double d : r.delays_ms)
        text += format(" %.1f", d);
    text += "\n\n```\n" + camera.summary() + "```\n";
    report("delay", text);
    if (ok)
        std::printf(
            "\nput this into config/m2_config.json, next to what is there:\n  \"estimator\": "
            "{\"camera_delay_ms\": %.1f}\n",
            r.mean_ms);
    return ok ? 0 : 1;
}

int bench_ball(const Config& c, double seconds) {
    CameraSource camera(c);
    std::printf("%swatching for %.0f s ...\n", camera.summary().c_str(), seconds);
    const BallDetector detector(c);
    int pictures = 0, longest_miss = 0, miss = 0;
    std::map<std::string, int> reasons;
    std::vector<double> columns, sizes, steps;
    double last = NaN;
    for (const double end = now_s() + seconds; now_s() < end && !interrupted; ++pictures) {
        const std::optional<Frame> f = camera.read();
        if (!f)
            break;
        const Detection d = detector.detect(f->image);
        miss = d.valid ? 0 : miss + 1;
        longest_miss = std::max(longest_miss, miss);
        if (!d.valid)
            ++reasons[d.reason];
        else {
            columns.push_back(d.col);
            sizes.push_back(d.diameter_px);
            if (std::isfinite(last))
                steps.push_back(std::fabs(d.col - last));
        }
        last = d.valid ? d.col : NaN;
    }
    if (pictures == 0)
        throw Error("the camera sends no pictures");
    const double found = 100.0 * static_cast<double>(columns.size()) / pictures;
    std::string text = format("# M2 bench: is the ball seen? %.0f s, no marks needed\n\n", seconds);
    text +=
        format("- **Ball found in %.1f %% of %d pictures**, longest time without it %d pictures\n",
               found, pictures, longest_miss);
    for (const auto& [reason, count] : reasons)
        text += format("  - %s: %d\n", reason.c_str(), count);
    if (!columns.empty()) {
        const double size = median(sizes);
        text += format(
            "- Size of the ball %.0f px (about 22 wanted; bigger = move the camera away)\n", size);
        text += format(
            "- Moved over %.0f px, about %.0f mm; change from picture to picture (median) %.2f "
            "px\n",
            percentile(columns, 100) - percentile(columns, 0),
            (percentile(columns, 100) - percentile(columns, 0)) * c.geometry.ball_diameter_mm /
                size,
            median(steps));
    }
    text += format("- Threshold %d\n\n```\n", c.detection.threshold) + camera.summary() + "```\n";
    report("ball", text);
    return found >= 95 ? 0 : 1;
}

}  // namespace m2
