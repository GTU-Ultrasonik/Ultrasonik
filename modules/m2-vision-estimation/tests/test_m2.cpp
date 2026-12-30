// The tests of M2, one group per requirement, on synthetic videos with a known truth.
//   test_m2            everything
//   test_m2 R2.8       one requirement
#include <algorithm>
#include <cstdio>
#include <numeric>
#include <opencv2/imgproc.hpp>
#include <set>
#include <sstream>

#include "delay.hpp"
#include "report.hpp"
#include "ultrasonik_contract.h"
#include "view.hpp"
#ifndef _WIN32
#include <fcntl.h>
#include <stdlib.h>
#include <termios.h>
#include <unistd.h>
#endif

using namespace m2;
using namespace m2test;

namespace {

const cv::Scalar GREY(165, 165, 165), ORANGE(30, 130, 240), BLUE(190, 95, 25), RED(50, 50, 215),
    VIOLET(170, 60, 150);

Config settings() {
    return Config::load(
        module_path("config/m2_config.example.json").string());  // never the local file
}

// One processed video: the truth and what M2 made of it, frame by frame.
struct Run {
    std::vector<double> t, truth, seen, raw, filtered, hand_truth, hand;
    std::vector<bool> raw_valid, filt_valid, bridged, has_ball;
    std::vector<std::string> reason;
    size_t size() const { return t.size(); }
    std::vector<double> flagged() const {
        std::vector<double> out;
        for (size_t i = 0; i < size(); ++i)
            out.push_back(bridged[i] ? filtered[i] : NaN);
        return out;
    }
};

Run process(const Scenario& scenario, VisionCore& core) {
    Synth video(scenario);
    Run r;
    for (int i = 0; i < video.frames(); ++i) {
        const SynthFrame s = video.next();
        Frame f;
        f.image = s.image;
        f.frame_no = static_cast<uint32_t>(s.frame_no);
        f.t_s = s.t_s;
        const Measurement m = core.measure(f);
        const HeightMsg msg = core.estimate(m);
        r.t.push_back(s.t_s);
        r.truth.push_back(s.truth_mm);
        r.seen.push_back(s.seen_mm);
        r.raw.push_back(msg.raw_valid ? msg.raw_mm : NaN);
        r.filtered.push_back(msg.filt_valid ? msg.filt_mm : NaN);
        r.hand_truth.push_back(s.hand_mm);
        r.hand.push_back(m.hand.valid ? m.hand.height_mm : NaN);
        r.raw_valid.push_back(msg.raw_valid);
        r.filt_valid.push_back(msg.filt_valid);
        r.bridged.push_back(msg.bridged);
        r.has_ball.push_back(s.has_ball);
        r.reason.push_back(msg.reason);
    }
    return r;
}

Run process(const Scenario& scenario, const Config& config = settings()) {
    VisionCore core(config);
    return process(scenario, core);
}

Scenario scenario(Path ball, double seconds, unsigned seed = 1) {
    Scenario s;
    s.ball = std::move(ball);
    s.duration_s = seconds;
    s.seed = seed;
    return s;
}

void plot_run(const std::string& name, const std::string& title, const Run& r,
              const std::vector<double>& truth) {
    plot(name, title, r.t,
         {{"true", GREY, truth, false, 5},
          {"raw", ORANGE, r.raw, true, 1},
          {"filtered", BLUE, r.filtered, false, 1},
          {"bridged", RED, r.flagged(), true, 3}});
}

// Root mean square and largest absolute difference of two series from t0 on, where both have a
// value.
struct Difference {
    double rms = NaN, largest = 0;
    int count = 0;
};
Difference difference(const std::vector<double>& t, const std::vector<double>& a,
                      const std::vector<double>& b, double t0) {
    Difference d;
    double sum = 0;
    for (size_t i = 0; i < t.size(); ++i)
        if (t[i] >= t0 && std::isfinite(a[i]) && std::isfinite(b[i])) {
            sum += (a[i] - b[i]) * (a[i] - b[i]);
            d.largest = std::max(d.largest, std::fabs(a[i] - b[i]));
            ++d.count;
        }
    d.rms = std::sqrt(sum / d.count);
    return d;
}

int count_from(const Run& r, const std::vector<bool>& flags, double t0, bool wanted = true) {
    int n = 0;
    for (size_t i = 0; i < r.size(); ++i)
        n += r.t[i] >= t0 && flags[i] == wanted;
    return n;
}
double share(const Run& r, const std::vector<bool>& flags, double t0, bool wanted = true) {
    return 100.0 * count_from(r, flags, t0, wanted) /
           (count_from(r, flags, t0, true) + count_from(r, flags, t0, false));
}
int valid_outputs(const Run& r, double t0 = -1) {
    return count_from(r, r.raw_valid, t0) + count_from(r, r.filt_valid, t0);
}

bool wait_for(const std::function<bool()>& condition, double seconds) {
    for (const double end = now_s() + seconds; now_s() < end; sleep_until(now_s() + 0.003))
        if (condition())
            return true;
    return condition();
}

// --- R2.2 ----------------------------------------------------------------------------------------

// 120 pictures per second; the processing is slowed down on purpose now and then.
void newest_frame_only() {
    struct Feed : Source {
        std::vector<cv::Mat> images;
        uint32_t n = 0;
        double t0 = now_s();
        std::optional<Frame> read() override {
            if (n >= 720)
                return std::nullopt;
            Frame f;
            f.t_s = n / 120.0;
            sleep_until(t0 + f.t_s);
            f.image = images[n % images.size()];
            f.frame_no = ++n;
            return f;
        }
    } feed;
    Scenario s = scenario(wave_path(), 0.5);
    s.fps = 120;
    for (Synth video(s); feed.images.size() < 60;)
        feed.images.push_back(video.next().image);
    feed.t0 = now_s();

    VisionCore core(settings());
    LatestSlot slot;
    Grabber grabber(feed, slot);
    std::vector<double> processing, waited;
    int stale = 0;
    uint32_t last = 0;
    bool in_order = true;
    cv::RNG rng(7);
    while (const std::optional<Frame> f = slot.take(1)) {
        stale += slot.newest() != f->frame_no;
        waited.push_back((now_s() - f->arrived_s) * 1000);
        const double start = now_s();
        core.process(*f);
        processing.push_back((now_s() - start) * 1000);
        in_order = in_order && f->frame_no > last;
        last = f->frame_no;
        if (rng.uniform(0.0, 1.0) < 0.03)
            sleep_until(now_s() + 0.025);
    }
    measured("processing time, 95th percentile, 120 fps", percentile(processing, 95), "<", 10,
             "ms");
    measured("frames taken while a newer one existed",
             100.0 * stale / static_cast<double>(processing.size()), "<=", 1, "%");
    measured("wait from arrival to processing, 95th percentile (one period: 8.33 ms)",
             percentile(waited, 95), "<=", 8.33, "ms");
    measured("frames skipped instead of queued", slot.skipped(), ">=", 1, "frames");
    check(in_order, "an older frame came after a newer one");
}

// --- R2.4, R2.5, R2.6 ----------------------------------------------------------------------------

void moving_ball(const std::string& name, const Path& path) {
    const Run r = process(scenario(path, 12, 11));
    plot_run("R2_4_" + name, "R2.4 " + name, r, r.truth);
    measured("filtered error, " + name, difference(r.t, r.filtered, r.truth, 1).rms, "<", 5,
             "mm RMS");
    measured("frames with a valid filtered height, " + name, share(r, r.filt_valid, 1), ">=", 95,
             "%");
}

void smoother_than_raw() {
    Scenario s = scenario(hold_path(), 10, 5);
    s.noise_sigma = 12;
    const Run r = process(s);
    plot_run("R2_5_still", "R2.5 still ball, strong noise", r, r.truth);
    auto spread = [&](const std::vector<double>& values) {
        std::vector<double> v;
        for (size_t i = 0; i < r.size(); ++i)
            if (r.t[i] >= 1 && r.raw_valid[i] && r.filt_valid[i])
                v.push_back(values[i]);
        const double mean =
            std::accumulate(v.begin(), v.end(), 0.0) / static_cast<double>(v.size());
        double sum = 0;
        for (double x : v)
            sum += (x - mean) * (x - mean);
        return std::sqrt(sum / static_cast<double>(v.size()));
    };
    measured("filtered spread / raw spread", spread(r.filtered) / spread(r.raw), "<", 0.5, "");
}

void light_and_glare(const std::string& name, const Path& path) {
    Scenario s = scenario(path, 10, 3);
    s.glare = s.flicker = true;
    const Run r = process(s);
    plot_run("R2_6_" + name, "R2.6 glare and flicker, " + name, r, r.seen);
    int wrong = 0;
    for (size_t i = 0; i < r.size(); ++i)
        wrong += r.t[i] >= 0.5 && r.raw_valid[i] && std::fabs(r.raw[i] - r.seen[i]) > 10;
    measured("invalid frames, " + name, share(r, r.raw_valid, 0.5, false), "<", 5, "%");
    measured("wrong valid readings (more than 10 mm off), " + name, wrong, "==", 0, "frames");
}

// --- R2.7 ----------------------------------------------------------------------------------------

void impossible_readings(const std::string& name, const Path& path) {
    const Scenario s = scenario(path, 22, 21);
    const Run clean = process(s);
    VisionCore core(settings());
    core.raw_hook = [](uint32_t frame, double h) {  // 200 readings, every 6th frame from 70 on
        const int i = (static_cast<int>(frame) - 70) / 6;
        if (frame < 70 || (frame - 70) % 6 || i >= 200)
            return h;
        return i % 4 == 0 ? (i % 8 ? 1080.0 : -40.0) : h + (i % 2 ? 100 : -100);
    };
    const Run r = process(s, core);
    plot_run("R2_7_" + name, "R2.7 200 impossible readings, " + name, r, r.truth);
    int accepted = 0;
    for (size_t i = 0; i < 200; ++i)
        accepted += r.raw_valid[70 + 6 * i];
    measured("impossible readings accepted of 200, " + name, accepted, "==", 0, "readings");
    measured("filtered height against the run without them, largest, " + name,
             difference(r.t, r.filtered, clean.filtered, 0).largest, "<", 3, "mm");
    measured("filtered error, " + name, difference(r.t, r.filtered, r.truth, 1).rms, "<", 5,
             "mm RMS");
    check(share(r, r.filt_valid, 1) > 99, "the filtered height stopped");
}

// --- R2.8 ----------------------------------------------------------------------------------------

void gaps(const std::string& name, const Path& path, double limit) {
    Scenario s = scenario(path, 1.5 + 1.2 * 20 + 1, 8);
    for (int n = 1; n <= 20; ++n)
        s.drops.emplace_back(static_cast<int>(60 * (1.5 + 1.2 * (n - 1))), n);
    const Run r = process(s);
    plot_run("R2_8_" + name, "R2.8 gaps of 1 to 20 frames, " + name, r, r.truth);
    double worst_error = 0, worst_ms = 0;
    int most = 0;
    for (const auto& [first, length] : s.drops) {
        const size_t start = static_cast<size_t>(first);
        const double last_real = r.t[start - 1];
        int bridged = 0;
        double invalid_at = NaN;
        for (size_t i = start; i < start + static_cast<size_t>(length); ++i) {
            check(!r.raw_valid[i], "a frame without a ball gave a real reading");
            if (r.bridged[i]) {
                ++bridged;
                worst_error = std::max(worst_error, std::fabs(r.filtered[i] - r.truth[i]));
                check(r.t[i] - last_real <= 0.080 + 1e-9, "bridged for more than 80 ms");
            }
            if (!r.filt_valid[i] && std::isnan(invalid_at))
                invalid_at = r.t[i];
            check(std::isnan(invalid_at) || !r.filt_valid[i], "valid again inside a gap");
        }
        most = std::max(most, bridged);
        if (length <= 4)
            check(bridged == length, format("a gap of %d frames was not bridged", length));
        if (length > 5)
            worst_ms = std::max(worst_ms, (invalid_at - last_real) * 1000);
    }
    measured("error while bridging, largest, " + name, worst_error, "<", limit, "mm");
    measured("long gap: invalid after the last real reading, " + name, worst_ms, "<=", 100, "ms");
    measured("most bridged frames in one gap, " + name, most, "<=", 5, "frames");
}

// --- R2.9 ----------------------------------------------------------------------------------------

Calibration calibration_before_the_knock() {
    VisionCore core(settings());
    Synth video(scenario(hold_path(), 1));
    Frame f;
    f.image = video.next().image;
    core.measure(f);
    return core.calibration().value();
}

void moved_camera() {
    const Calibration before = calibration_before_the_knock();
    int valid = 0;
    for (const auto& [dx, dy] : std::vector<std::pair<double, double>>{{6, 0}, {-4, 0}, {3, 2}}) {
        Scenario s = scenario(wave_path(), 4);
        s.shift_x = dx;
        s.shift_y = dy;
        VisionCore core(settings(), before);
        const Run r = process(s, core);
        valid += valid_outputs(r);
        check(std::all_of(r.reason.begin(), r.reason.end(),
                          [](const std::string& w) { return w == "camera moved"; }),
              "another reason than 'camera moved'");
    }
    measured("valid outputs, camera moved before the start (3 directions)", valid, "==", 0,
             "frames");
    VisionCore same(settings(), before);
    const Run control = process(scenario(wave_path(), 3), same);
    measured("valid raw heights with the camera in its place",
             share(control, control.raw_valid, 0.5), ">=", 99, "%");

    Config c = settings();
    c.checks.mark_check_interval_s = 0.5;
    Scenario s = scenario(wave_path(), 6);
    s.shift_x = 6;
    s.shift_from_s = 3.2;
    const Run r = process(s, c);
    double found = NaN;
    for (size_t i = 0; i < r.size() && std::isnan(found); ++i)
        if (r.t[i] >= 3.2 && !r.raw_valid[i])
            found = r.t[i];
    measured("camera moved while running: found after (checked every 0.5 s here)",
             (found - 3.2) * 1000, "<=", 517, "ms");
    measured("valid outputs after that", valid_outputs(r, found), "==", 0, "frames");
}

// Tape of 2 cm and a lowest mark 30 mm below the grille, as on the real rig.
void wide_and_shifted_marks() {
    Scenario s = scenario(wave_path(), 6, 51);
    s.glare = s.flicker = true;
    double worst = 0;
    int valid = 0, frames = 0;
    for (double thick : {10.0, 20.0, 30.0}) {
        s.mark_mm = thick;
        const Run r = process(s);
        const Difference d = difference(r.t, r.raw, r.seen, 0.5);
        worst = std::max(worst, d.largest);
        valid += d.count;
        frames += count_from(r, r.raw_valid, 0.5, true) + count_from(r, r.raw_valid, 0.5, false);
    }
    measured("valid frames with marks of 1, 2 and 3 cm", 100.0 * valid / frames, ">=", 95, "%");
    measured("largest error of the raw height with them", worst, "<", 10, "mm");

    Config c = settings();
    for (double& h : c.geometry.mark_heights_mm)
        h -= 30;
    s.mark_mm = 20;
    s.ball = hold_path(50);  // 50 mm above the lowest mark is 20 mm above the grille
    const Run low = process(s, c);
    std::vector<double> heights;
    for (size_t i = 0; i < low.size(); ++i)
        if (low.filt_valid[i])
            heights.push_back(low.filtered[i]);
    measured("resting ball, lowest mark 30 mm below the grille: distance from 20 mm",
             std::fabs(median(heights) - 20), "<", 3, "mm");
}

// The same rig with the lamps far away (dark) and near (the black panel turns grey): the colour of
// the marks, the ball and the hand must be found with the same settings.
void weak_and_strong_light() {
    const Config c = settings();
    Scenario s = scenario(wave_path(), 4);
    s.hand.path = wave_path(500, 250, 0.2);
    for (const auto& [name, gain, grey] :
         {std::tuple{"weak light", 0.6, 0.0}, std::tuple{"strong light", 1.0, 45.0}}) {
        Synth video(s);
        const BallDetector ball(c);
        const HandDetector hand(c);
        int marks = 0, balls = 0, hands = 0;
        const int n = 200;
        for (int i = 0; i < n; ++i) {
            const SynthFrame f = video.next();
            cv::Mat image;
            f.image.convertTo(image, -1, gain, grey);
            const auto found = find_marks(image, c.geometry.mark_band, c.detection.mark_yellow);
            if (found.size() != c.geometry.mark_heights_mm.size())
                continue;
            ++marks;
            const Calibration cal = Calibration::fit(found, c);
            const Detection d = ball.detect(image);
            balls += d.valid && std::fabs(cal.to_height(d.col) - f.seen_mm) < 10;
            const Hand h = hand.detect(image, cal);
            hands += h.valid && std::fabs(h.height_mm - f.hand_mm) < 15;
        }
        measured(std::string(name) + ": pictures with all marks", 100.0 * marks / n, ">=", 99, "%");
        measured(std::string(name) + ": ball within 10 mm", 100.0 * balls / n, ">=", 99, "%");
        measured(std::string(name) + ": hand within 15 mm", 100.0 * hands / n, ">=", 99, "%");
    }
}

// The window puts a black dot on every mark that the program finds now, wrong ones included.
void marks_in_the_window() {
    const Config c = settings();
    VisionCore core(c);
    View view(c);
    Synth video(scenario(hold_path(), 1));
    Frame f;
    f.image = video.next().image;
    cv::rectangle(f.image, {58, c.geometry.mark_band.y0 - 4}, {63, c.geometry.mark_band.y1 + 4},
                  cv::Scalar(40, 220, 230), cv::FILLED);  // a wrong mark between 0 and 100 mm
    const std::vector<double> found =
        find_marks(f.image, c.geometry.mark_band, c.detection.mark_yellow);
    view.push(HeightMsg{}, Measurement{}, f);
    const cv::Mat window = view.draw(core);
    size_t dots = 0;
    for (double col : found) {
        const int x = 16 + (c.geometry.mark_band.y0 + c.geometry.mark_band.y1) / 2;
        const int y = 48 + c.camera.width - 1 - static_cast<int>(std::lround(col));
        dots += cv::norm(window.at<cv::Vec3b>(y, x)) < 30;
    }
    measured("marks found, one wrong mark added to the 11", static_cast<double>(found.size()),
             "==", 12, "");
    measured("dots in the window", static_cast<double>(dots), "==", 12, "");
}

void no_ball_or_slow_camera() {
    Scenario s = scenario(hold_path(), 4);
    s.no_ball = true;
    measured("valid outputs without a ball", valid_outputs(process(s)), "==", 0, "frames");
    int valid = 0;
    for (double fps : {30.0, 45.0, 52.0}) {
        Scenario slow = scenario(wave_path(), 4);
        slow.fps = fps;
        valid += valid_outputs(process(slow));
    }
    measured("valid outputs at 30, 45 and 52 fps (floor: 55)", valid, "==", 0, "frames");
}

void seen_without_marks() {
    Scenario s = scenario(wave_path(), 4, 41);
    s.no_marks = true;
    s.hand.path = hold_path(500);
    VisionCore core(settings());
    core.set_hand_mode(true);
    Synth video(s);
    int seen = 0, valid = 0;
    for (int i = 0; i < video.frames(); ++i) {
        const SynthFrame v = video.next();
        Frame f;
        f.image = v.image;
        f.frame_no = static_cast<uint32_t>(i);
        f.t_s = v.t_s;
        const Measurement m = core.measure(f);
        const HeightMsg msg = core.estimate(m);
        seen += m.seen.valid && std::fabs(m.seen.col - s.camera.col_of_ball(v.seen_mm)) < 2;
        valid += msg.raw_valid || msg.filt_valid || msg.hand_valid;
    }
    measured("ball seen in the picture without any marks", 100.0 * seen / video.frames(), ">=", 99,
             "%");
    measured("valid outputs without any marks", valid, "==", 0, "frames");
}

// --- R2.10 ---------------------------------------------------------------------------------------

void delay_compensated() {
    const Path path = wave_path();
    Scenario s = scenario(path, 10, 4);
    s.delay_s = 0.040;
    auto lag = [&](double compensated_ms) {
        Config c = settings();
        c.estimator.camera_delay_ms = compensated_ms;
        const Run r = process(s, c);
        if (compensated_ms > 0)
            plot_run("R2_10_delay", "R2.10 camera delay 40 ms, compensated", r, r.truth);
        double best = NaN, least = 1e18;
        for (double ms = -80; ms < 80; ms += 0.25) {
            double sum = 0;
            for (size_t i = 0; i < r.size(); ++i)
                if (r.t[i] >= 1 && r.filt_valid[i])
                    sum += std::pow(r.filtered[i] - path(r.t[i] - ms / 1000), 2);
            if (sum < least) {
                least = sum;
                best = ms;
            }
        }
        return std::fabs(best);
    };
    measured("lag without compensation, 40 ms camera delay (for comparison)", lag(0), ">", 25,
             "ms");
    measured("lag with compensation", lag(40), "<", 15, "ms");
}

// --- R2.11 ---------------------------------------------------------------------------------------

struct Partner {  // plays M5
    UdpSocket socket;
    uint32_t session = random_session(), request = 0;
    double worst_ms = 0;
    Json ask(int port, const std::string& text) {
        const double start = now_s();
        socket.send(text, "127.0.0.1", port);
        std::string ack;
        if (!socket.receive(ack, 1))
            throw Error("no ack");
        worst_ms = std::max(worst_ms, (now_s() - start) * 1000);
        check(contract_problems(ack).empty(),
              "the ack breaks the contract: " + contract_problems(ack) + " " + ack);
        return Json::parse(ack);
    }
    Json set(int port, const std::string& param, double value) {
        return ask(port, write_set(session, 0, ++request, param, value, "m5"));
    }
};

void live_settings() {
    Config c = settings();
    c.outputs.command_bind = "127.0.0.1";
    VisionCore core(c);
    SyntheticSource source(scenario(wave_path(), 60));
    Outputs out;
    out.command_port = 0;
    VisionApp app(c, source, core, std::move(out));
    const int port = app.command_port();
    Partner m5;
    check(wait_for([&] { return app.frames() > 20; }, 3), "the program does not run");

    for (const auto& [param, value, applied] :
         std::vector<std::tuple<std::string, double, double>>{{"threshold", 160, 160},
                                                              {"filter_strength", 0.3, 0.3},
                                                              {"threshold", 175.4, 175},
                                                              {"hand_follow", 1, 1}}) {
        const Json ack = m5.set(port, param, value);
        check(
            ack.num("ok") == 1 && ack.num("applied") == applied && ack.str_or("param", "") == param,
            param + " not applied");
    }
    check(core.params()["threshold"] == 175 && core.params()["filter_strength"] == 0.3 &&
              core.hand_mode(),
          "wrong values in force");
    check(
        m5.ask(port,
               format(
                   "{\"type\":\"command\",\"src\":\"m5\",\"session\":%u,\"t\":0,\"request_id\":77,"
                   "\"cmd\":\"recalibrate\"}",
                   m5.session))
                .num("ok") == 1,
        "recalibrate refused");
    measured("time to the ack, longest", m5.worst_ms, "<=", 200, "ms");

    const auto before = core.params();
    for (const auto& [param, value, reason] :
         std::vector<std::tuple<std::string, double, std::string>>{
             {"threshold", 999, "out_of_range"},
             {"filter_strength", -0.1, "out_of_range"},
             {"exposure", 3, "unknown_param"}}) {
        const Json ack = m5.set(port, param, value);
        check(ack.num("ok") == 0 && ack.str_or("reason", "") == reason,
              param + " was not refused with " + reason);
    }
    check(m5.ask(port,
                 "{\"type\":\"command\",\"src\":\"m5\",\"session\":1,\"t\":0,\"request_id\":5,"
                 "\"cmd\":\"set\","
                 "\"param\":\"threshold\",\"value\":\"high\"}")
                  .str_or("reason", "") == "not_a_number",
          "text was taken as a number");
    check(core.params() == before, "a refused command changed something");

    const std::string first = write_set(m5.session, 0, 4242, "threshold", 150, "m5");
    const std::string again = write_set(m5.session, 0, 4242, "threshold", 190, "m5");
    const Json a = m5.ask(port, first), b = m5.ask(port, again);
    check(a.num("applied") == 150 && b.num("applied") == 150 && core.params()["threshold"] == 150,
          "a repeated request was carried out twice");
}

// --- R2.12 ---------------------------------------------------------------------------------------

void estimator_fails() {
    const std::set<uint32_t> bad = {120, 121, 122, 123, 124, 125, 126,
                                    127, 128, 129, 300, 301, 450};
    VisionCore core(settings());
    core.estimator_hook = [&](uint32_t frame) {
        if (bad.count(frame))
            throw std::runtime_error("forced");
    };
    const Run r = process(scenario(wave_path(), 10), core);
    for (uint32_t i : bad) {
        check(r.raw_valid[i], "the raw height stopped too");
        check(!r.filt_valid[i], "a filtered height was sent although the estimator failed");
    }
    for (size_t i : {129u, 301u, 450u})
        check(
            std::any_of(r.filt_valid.begin() + static_cast<long>(i) + 1,
                        r.filt_valid.begin() + static_cast<long>(i) + 6, [](bool v) { return v; }),
            "no recovery within 5 frames");
    measured("forced estimator errors handled", core.estimator_errors,
             "==", static_cast<double>(bad.size()), "errors");
}

void killed_and_restarted() {
#ifdef _WIN32
    skip("the test ends the program with a POSIX signal");
#else
    UdpSocket m5("127.0.0.1", 0);
    Child supervisor({M2_PROGRAM, "supervise", "--source", "synth:hold", "--duration", "600",
                      "--no-command", "--udp", format("127.0.0.1:%d", m5.port())});
    auto session = [&](double seconds, double not_this) {
        std::string data;
        for (const double end = now_s() + seconds; now_s() < end;)
            if (m5.receive(data, 0.05))
                if (const double s = Json::parse(data).num("session"); s != not_this)
                    return s;
        return -1.0;
    };
    const double first = session(10, -1);
    check(first > 0, "the program did not start");
    // The supervisor's only child, whatever its number is.
    const std::string kill = format("pkill -KILL -P %ld", supervisor.id());
    const double start = now_s();
    check(std::system(kill.c_str()) == 0, "could not end the program");
    const double second = session(5, first);
    check(second > 0, "no heights after the restart");
    measured("killed program sends heights again (new session) after", now_s() - start, "<=", 2,
             "s");
#endif
}

// --- R2.13, contract -----------------------------------------------------------------------------

void settings_and_profiles() {
    const Config c = settings();
    check(c.camera.width == 640 && c.camera.height == 480 && c.camera.fps >= 60, "camera settings");
    for (const char* name : {"linux", "windows", "darwin", "ps3eye"}) {
        const CameraProfile p = load_camera_profile(name);
        check(!p.backends.empty() && !p.settings.empty(), std::string("profile ") + name);
    }
    check(load_camera_profile("ps3eye").fourcc == "YUYV", "the PS3 Eye has no MJPG");
    check(time_stamp().find_first_of("<>:\"/\\|?*") == std::string::npos,
          "file names must work on Windows");
    const fs::path file = fs::temp_directory_path() / ("m2_calibration_" + time_stamp() + ".json");
    const Calibration a = calibration_before_the_knock();
    a.save(file);
    const std::optional<Calibration> b = Calibration::load(file);
    fs::remove(file);
    check(b && b->to_height(123.4) == a.to_height(123.4),
          "a saved calibration reads back the same");
    check(std::fabs(a.to_column(a.to_height(400)) - 400) < 1e-6, "height to column and back");
}

void serial_output() {
#ifdef _WIN32
    skip("needs a pseudo terminal");
#else
    const int m3 = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);  // the other end of the cable
    check(m3 >= 0 && grantpt(m3) == 0 && unlockpt(m3) == 0, "no pseudo terminal");
    const Config c = settings();
    VisionCore core(c);
    SyntheticSource source(scenario(wave_path(), 2));
    std::vector<HeightMsg> sent;
    Outputs out;
    out.serial = std::make_unique<SerialPort>(ptsname(m3), 115200);
    VisionApp app(c, source, core, std::move(out),
                  [&](const HeightMsg& m, const Measurement&, const Frame&) { sent.push_back(m); });
    uc_decoder_t decoder;
    uc_decoder_init(&decoder);
    std::vector<uc_height_t> got;
    uint32_t next_seq = 1;
    for (double quiet = now_s(); !app.finished() || now_s() - quiet < 0.2;) {
        uint8_t buffer[256];
        const ssize_t n = ::read(m3, buffer, sizeof buffer);
        if (n <= 0) {
            sleep_until(now_s() + 0.002);
            continue;
        }
        quiet = now_s();
        uc_frame_t f;
        for (ssize_t i = 0; i < n; ++i)
            if (uc_decoder_feed(&decoder, buffer[i], &f)) {
                uc_height_t h;
                check(f.type == UC_HEIGHT && f.session == app.session() && f.seq == next_seq++ &&
                          uc_unpack_height(f.payload, f.len, &h),
                      "wrong frame");
                got.push_back(h);
            }
    }
    ::close(m3);
    measured("heights decoded by M3's decoder, 2 s at 60 fps", static_cast<double>(got.size()),
             ">=", 100, "frames");
    check(got.size() == sent.size() && decoder.crc_errors == 0 && app.serial_dropped() == 0,
          "frames were lost");
    for (size_t i = 0; i < std::min(got.size(), sent.size()); ++i)
        check(got[i].frame_no == sent[i].frame_no && got[i].flags == sent[i].flags(),
              "different content");
#endif
}

void live_camera() {
    if (!std::getenv("M2_CAMERA"))
        skip("needs the camera (set M2_CAMERA=1)");
    const Config c = settings();
    CameraSource camera(c);
    const std::optional<Frame> f = camera.read();
    check(f && f->image.cols == c.camera.width && f->image.rows == c.camera.height,
          "no picture of the wanted size");
}

// The LED test of the camera delay with a simulated camera whose delay is known, and a stand-in for
// the ESP32 behind a pseudo terminal.
void led_delay_tool() {
#ifdef _WIN32
    skip("needs a pseudo terminal");
#else
    const int wire = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    check(wire >= 0 && grantpt(wire) == 0 && unlockpt(wire) == 0, "no pseudo terminal");
    std::mutex lock;
    std::vector<std::pair<double, bool>> switched = {{-1e9, false}};
    std::atomic<bool> stop{false};
    std::thread board([&] {
        while (!stop) {
            char c;
            if (::read(wire, &c, 1) != 1) {
                sleep_until(now_s() + 0.0003);
                continue;
            }
            if (c == '0' || c == '1') {
                std::lock_guard<std::mutex> guard(lock);
                switched.emplace_back(now_s(), c == '1');
            }
            const char answer = c == '?' ? 'r' : c;
            if (::write(wire, &answer, 1) != 1)
                break;
        }
    });

    struct Camera : Source {  // the LED saturates the picture at 40 % of its light
        std::mutex& lock;
        const std::vector<std::pair<double, bool>>& switched;
        double delay, t0 = now_s();
        uint32_t n = 0;
        Camera(std::mutex& l, const std::vector<std::pair<double, bool>>& s, double d)
            : lock(l), switched(s), delay(d) {}
        std::optional<Frame> read() override {
            Frame f;
            const double t = t0 + ++n / 60.0;
            sleep_until(t);
            double light = 0;
            {
                std::lock_guard<std::mutex> guard(lock);
                for (int i = 0; i < 40; ++i) {  // exposure of 8 ms around the moment that is shown
                    const double at = t - delay + 0.008 * ((i + 0.5) / 40 - 0.5);
                    bool on = false;
                    for (const auto& [when, state] : switched)
                        if (when <= at)
                            on = state;
                    light += on / 40.0;
                }
            }
            f.image = cv::Mat(480, 640, CV_8UC3, cv::Scalar::all(20));
            f.image(cv::Rect(300, 236, 9, 9)) =
                cv::Scalar::all(20 + 230 * std::min(1.0, light / 0.4));
            f.frame_no = n;
            f.t_s = t;
            return f;
        }
    };
    try {
        LedBoard led(ptsname(wire));
        for (double delay : {0.022, 0.041}) {
            Camera camera(lock, switched, delay);
            const DelayResult r = measure_delay(camera, [&](bool on) { return led.set(on); }, 3, 8);
            measured(
                format("LED test, simulated camera with a delay of %.0f ms: error", delay * 1000),
                std::fabs(r.mean_ms - delay * 1000), "<", 1.5, "ms");
            measured("LED test, largest deviation of one repetition", r.largest_deviation_ms,
                     "<=", 5, "ms");
            check(r.missed == 0 && std::abs(r.led.x - 304) <= 3 && std::abs(r.led.y - 240) <= 3,
                  "the LED was not found where it is");
        }
    } catch (const std::exception& error) {
        check(false, error.what());
    }
    stop = true;
    board.join();
    ::close(wire);
#endif
}

std::vector<std::pair<std::string, HeightMsg>> golden_messages() {
    HeightMsg good, bridged, invalid;
    good.frame_no = 1234, good.capture_us = 20583333, good.raw_mm = 512.4, good.raw_valid = true;
    good.filt_mm = 510.6, good.vel_mm_s = -87.2, good.filt_valid = true, good.fps = 60.1;
    bridged.frame_no = 1235, bridged.capture_us = 20600000, bridged.filt_mm = 509.1,
    bridged.vel_mm_s = -86;
    bridged.filt_valid = bridged.bridged = true, bridged.fps = 59.9, bridged.reason = "no ball";
    invalid.frame_no = 7, invalid.capture_us = 116667, invalid.reason = "camera moved";
    return {{"valid, filtered", good}, {"bridged", bridged}, {"all invalid", invalid}};
}

void golden_bytes() {
    check(uc_crc16(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0x29B1, "CRC");
    const Json golden = Json::parse(read_file(module_path("fixtures/height_vectors.json")));
    int same = 0;
    for (const Json& vector : golden.at("frames").items)
        for (const auto& [name, msg] : golden_messages())
            if (name == vector.str_or("name", "")) {
                std::string hex;
                for (const char c : msg.frame(static_cast<uint32_t>(vector.num("session")),
                                              static_cast<uint32_t>(vector.num("seq"))))
                    hex += format("%02x", static_cast<unsigned char>(c));
                check(hex == vector.str_or("hex", ""), name + ": other bytes");
                ++same;
            }
    measured("golden height frames compared", same, "==", 3, "frames");
}

void json_messages() {
    for (auto [name, msg] : golden_messages())
        for (bool hand : {false, true}) {
            msg.hand_mode = hand;
            const std::string text = msg.json(0xABC, 42, 9), problems = contract_problems(text);
            check(problems.empty(), name + ": " + problems);
            check(
                Json::parse(text).at("raw_mm").kind == (msg.raw_valid ? Json::NUMBER : Json::NONE),
                "null when invalid");
        }
    check(contract_problems(write_set(1, 2, 3, "centre_mm", 500)).empty(), "command to M4");
    check(contract_problems(write_mode(1, 2, 3, "hold")).empty(), "mode command to M4");
}

// The readings of a video and what the Python version of December 2026 made of them.
void same_as_python() {
    std::istringstream in(read_file(module_path("fixtures/python_reference.csv")));
    std::string line;
    std::getline(in, line);
    HeightEstimator estimator(settings().estimator);
    double worst_h = 0, worst_v = 0;
    int frames = 0, flags = 0;
    while (std::getline(in, line)) {
        std::vector<double> v;
        std::istringstream cells(line);
        for (std::string cell; std::getline(cells, cell, ',');)
            v.push_back(std::strtod(cell.c_str(), nullptr));
        const Estimate e =
            estimator.step(static_cast<int64_t>(v[0]), v[1],
                           std::isfinite(v[2]) ? std::optional<double>(v[2]) : std::nullopt);
        flags += e.valid != (v[5] != 0) || e.bridged != (v[6] != 0);
        if (e.valid && v[5] != 0) {
            worst_h = std::max(worst_h, std::fabs(e.h_mm - v[3]));
            worst_v = std::max(worst_v, std::fabs(e.v_mm_s - v[4]));
        }
        ++frames;
    }
    measured("frames with other flags than the Python version, of 480", flags, "==", 0, "frames");
    measured("filtered height against the Python version, largest", worst_h, "<", 1e-6, "mm");
    measured("velocity against the Python version, largest", worst_v, "<", 1e-6, "mm/s");
    check(frames == 480, "the reference file is not complete");
}

// --- Hand mode -----------------------------------------------------------------------------------

Run process_hand(const Scenario& s, bool learn = false) {
    VisionCore core(settings());
    core.set_hand_mode(true);
    if (learn)
        core.learn_background();
    return process(s, core);
}

void hand_height() {
    double worst = 0;
    int missed = 0, frames = 0;
    for (double thickness : {20.0, 32.0, 45.0})
        for (double slope : {-0.25, 0.0, 0.25}) {
            Scenario s = scenario(wave_path(500, 150, 0.5), 5, 31);
            s.glare = s.flicker = true;
            s.hand.path = wave_path(500, 350, 0.2);
            s.hand.thickness_mm = thickness;
            s.hand.slope = slope;
            const Run r = process_hand(s);
            for (size_t i = 0; i < r.size(); ++i) {
                if (r.t[i] < 0.5)
                    continue;
                ++frames;
                missed += !std::isfinite(r.hand[i]);
                if (std::isfinite(r.hand[i]))
                    worst = std::max(worst, std::fabs(r.hand[i] - r.hand_truth[i]));
            }
            if (thickness == 32.0 && slope > 0)
                plot("hand_height", "Hand: measured against true height", r.t,
                     {{"true", GREY, r.hand_truth, false, 5},
                      {"measured", VIOLET, r.hand, true, 1}});
        }
    measured("height of the hand, largest error (9 hands, 150 to 850 mm)", worst, "<", 15, "mm");
    measured("frames in which the hand was missed", 100.0 * missed / frames, "<", 1, "%");
}

void hand_and_ball_together() {
    Scenario s = scenario(wave_path(), 8, 32);
    s.glare = s.flicker = true;
    s.hand.path = wave_path(500, 300, 0.25);
    const Run with = process_hand(s);
    measured("error of the ball's height with a hand beside the tube",
             difference(with.t, with.filtered, with.truth, 1).rms, "<", 5, "mm RMS");
    measured("invalid frames of the ball with a hand beside the tube",
             share(with, with.raw_valid, 0.5, false), "<", 5, "%");
}

void not_a_hand() {
    int taken = 0;
    auto count = [&](const Scenario& s, bool learn = false) {
        for (double h : process_hand(s, learn).hand)
            taken += std::isfinite(h);
    };
    Scenario empty = scenario(wave_path(), 3, 33);
    empty.glare = empty.flicker = true;
    count(empty);
    Scenario upright = scenario(hold_path(), 3, 34);  // a hand with the palm to the camera
    upright.hand.path = hold_path(500);
    upright.hand.thickness_mm = 230;
    count(upright);
    Scenario stick = upright;
    stick.hand.thickness_mm = 6;
    count(stick);
    Scenario far = upright;  // only its fingertips reach into the zone
    far.hand.thickness_mm = 32;
    far.hand.gap_mm = 330;
    count(far);
    measured("frames in which something else was taken for a hand (4 videos)", taken, "==", 0,
             "frames");
}

void background_learned() {
    Scenario s = scenario(hold_path(), 5, 35);
    s.patch_level = 85;  // brighter than the threshold for a hand
    s.hand.path = wave_path(400, 100, 0.2);
    s.hand.from_s = 1;
    const Run r = process_hand(s, true);
    const Difference d = difference(r.t, r.hand, r.hand_truth, 1.1);
    measured("height of the hand in front of a grey object, after learning the background",
             d.largest, "<", 15, "mm");
    check(d.count > 200, "the hand was missed");
}

void hand_beside_a_wall() {
    Scenario s = scenario(hold_path(), 4, 36);
    s.patch_level =
        150;  // as bright as the hand and much bigger, like the floor in the first real test
    s.hand.path = wave_path(700, 80, 0.3);
    const Run r = process_hand(s);
    const Difference d = difference(r.t, r.hand, r.hand_truth, 0.5);
    measured("height of the hand beside a big bright object", d.largest, "<", 15, "mm");
    measured("pictures with the hand, of 210", d.count, ">=", 205, "frames");
}

// The floor in front of the rig is flat and long too, as in the second real test: without a hand it
// must not be taken for one, and with a hand it must not win against it.
void hand_above_a_bright_floor() {
    Scenario s = scenario(hold_path(), 4, 37);
    s.floor_level = 150;
    const Run empty = process_hand(s);
    int taken = 0;
    for (double h : empty.hand)
        taken += std::isfinite(h);
    measured("frames in which a bright floor was taken for a hand", taken, "==", 0, "frames");
    s.hand.path = wave_path(600, 200, 0.3);
    const Run r = process_hand(s);
    const Difference d = difference(r.t, r.hand, r.hand_truth, 0.5);
    measured("height of the hand above a bright floor", d.largest, "<", 15, "mm");
    measured("pictures with the hand above a bright floor, of 210", d.count, ">=", 205, "frames");
}

void follower_rules() {
    const Config::Hand s = settings().hand;
    auto hand = [](double h) {
        Hand x;
        x.valid = true;
        x.height_mm = h;
        return x;
    };
    HandFollower f(s);
    double t = 0;
    int sent = 0;
    auto feed = [&](const Hand& h, int frames) {
        std::optional<double> last;
        for (int i = 0; i < frames; ++i, t += 1 / 60.0)
            if (const auto target = f.step(t, h)) {
                last = target;
                ++sent;
            }
        return last;
    };
    check(!feed(hand(500), s.acquire_frames - 1),
          "followed a hand that was seen only for a moment");
    feed({}, 30);
    const auto first = feed(hand(500), 60);
    check(first && std::fabs(*first - 500) < 1, "does not go to the hand");
    sent = 0;
    check(!feed({}, 300) && f.target_mm() == *first, "the target changed after the hand had gone");
    const auto high = feed(hand(1000), 200), low = feed(hand(5), 200);
    check(high && *high == s.target_max_mm && low && *low == s.target_min_mm,
          "left the allowed range");
    sent = 0;
    for (int i = 0; i < 300; ++i)
        feed(hand(300 + i), 1);
    measured("targets per second while the hand moves", sent / 5.0, "<=", 10.5, "1/s");
    check(sent > 30, "too few targets");
}

void ball_goes_to_the_hand() {
    // The whole program: camera, hand, target, and a simulated ball that flies to the target.
    Config c = settings();
    UdpSocket m4("127.0.0.1", 0);
    c.hand.port = m4.port();
    Scenario s = scenario_from("follow,hand=650,handoff=9", 12);
    s.hand.path = [](double t) {
        return t < 5 ? 650.0 : std::max(350.0, 650 - 100 * (t - 5));
    };
    VisionCore core(c);
    core.set_hand_mode(true);
    SyntheticSource source(s);
    Outputs out;
    out.ball_target = source.ball_target();
    out.hand_targets = true;
    std::vector<double> t, ball, hand, target;
    VisionApp app(c, source, core, std::move(out),
                  [&](const HeightMsg& msg, const Measurement& m, const Frame&) {
                      t.push_back(m.t_s);
                      ball.push_back(msg.filt_valid ? msg.filt_mm : NaN);
                      hand.push_back(msg.hand_valid ? msg.hand_mm : NaN);
                      target.push_back(msg.hand_target_mm);
                  });
    check(wait_for([&] { return app.finished(); }, 20), "the program did not end");
    app.stop();
    plot("hand_follow", "Hand mode: the hand goes up, comes down and goes away at 9 s", t,
         {{"hand", VIOLET, hand, true, 1},
          {"target sent", RED, target, false, 1},
          {"ball", BLUE, ball, false, 2}});
    auto error = [&](double from, double to, double wanted) {
        double worst = 0;
        for (size_t i = 0; i < t.size(); ++i)
            if (t[i] >= from && t[i] < to)
                worst = std::max(worst, std::fabs(ball[i] - wanted));
        return worst;
    };
    measured("ball beside a still hand, largest distance (simulated ball)", error(4, 5, 650), "<",
             15, "mm");
    measured("ball after the hand has gone, largest distance from its last height",
             error(10.5, 12, 350), "<", 15, "mm");

    std::string data;
    int commands = 0;
    bool mode_first = false;
    double last = NaN;
    while (m4.receive(data, 0.05)) {
        check(contract_problems(data).empty(),
              "a command to M4 breaks the contract: " + contract_problems(data));
        const Json m = Json::parse(data);
        if (++commands == 1)
            mode_first = m.str_or("cmd", "") == "mode" && m.str_or("mode", "") == "hold";
        else
            check(m.str_or("param", "") == "centre_mm", "another command than centre_mm");
        last = m.num_or("value", last);
    }
    check(mode_first, "the first command must stop a wave (mode hold)");
    measured("last target M4 got, distance from the hand", std::fabs(last - 350), "<", 10, "mm");
}

}  // namespace

int main(int argc, char** argv) {
    const Path slow = wave_path(500, 50, 0.1);
    add("Contract", "height frames are the golden bytes", golden_bytes);
    add("Contract", "JSON messages fit the contract's tables", json_messages);
    add("Contract", "estimator gives the Python version's numbers", same_as_python);
    add("Bench", "LED test of the camera delay, simulated camera", led_delay_tool);
    add("R2.2", "only the newest frame, in time", newest_frame_only);
    add("R2.4", "moving ball, wave", [] { moving_ball("wave", wave_path()); });
    add("R2.4", "moving ball, step", [] { moving_ball("step", step_path()); });
    add("R2.5", "filtered height is smoother", smoother_than_raw);
    add("R2.6", "glare and LED display, wave", [] { light_and_glare("wave", wave_path()); });
    add("R2.6", "glare and LED display, step", [] { light_and_glare("step", step_path()); });
    add("R2.6", "ball rests on the glare spot",
        [] { light_and_glare("hold_on_spot", hold_path(321)); });
    add("R2.7", "impossible readings, still ball",
        [] { impossible_readings("hold", hold_path()); });
    add("R2.7", "impossible readings, wave", [] { impossible_readings("wave", wave_path()); });
    add("R2.8", "gaps, still ball", [] { gaps("hold", hold_path(), 5); });
    add("R2.8", "gaps, slow ball", [=] { gaps("slow", slow, 5); });
    add("R2.8", "gaps, wave", [] { gaps("wave", wave_path(), 15); });
    add("R2.9", "camera was moved", moved_camera);
    add("R2.9", "no marks: the ball is only shown", seen_without_marks);
    add("R2.4", "tape marks as on the rig", wide_and_shifted_marks);
    add("R2.4", "the window shows the marks found", marks_in_the_window);
    add("R2.6", "lamps far away and near", weak_and_strong_light);
    add("R2.9", "no ball, slow camera", no_ball_or_slow_camera);
    add("R2.10", "camera delay is compensated", delay_compensated);
    add("R2.11", "live settings and acks", live_settings);
    add("R2.12", "estimator fails, raw height goes on", estimator_fails);
    add("R2.12", "killed program comes back", killed_and_restarted);
    add("R2.13", "settings, camera profiles, saved calibration", settings_and_profiles);
    add("R2.13", "serial output, read like M3 does", serial_output);
    add("R2.13", "live camera opens", live_camera);
    add("Hand", "height of the hand", hand_height);
    add("Hand", "the hand does not disturb the ball", hand_and_ball_together);
    add("Hand", "other things are not taken for a hand", not_a_hand);
    add("Hand", "background that is not black", background_learned);
    add("Hand", "a bright floor or wall beside the hand", hand_beside_a_wall);
    add("Hand", "a bright floor under the hand", hand_above_a_bright_floor);
    add("Hand", "rules for the target", follower_rules);
    add("Hand", "the ball goes to the hand, whole program", ball_goes_to_the_hand);
    return run_all(argc > 1 ? argv[1] : "");
}
