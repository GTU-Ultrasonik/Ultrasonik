#include "view.hpp"

#include <algorithm>
#include <cstdio>
#include <opencv2/highgui.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

namespace m2 {

namespace {

const cv::Scalar INK(40, 40, 40), GREY(150, 150, 150), LIGHT(225, 225, 225), WHITE(255, 255, 255),
    BLACK(0, 0, 0);
const cv::Scalar ORANGE(30, 130, 240), BLUE(190, 95, 25), GREEN(70, 170, 40), RED(50, 50, 215),
    VIOLET(170, 60, 150);
constexpr double SECONDS = 8;

void write(cv::Mat& image, const std::string& text, cv::Point at, double size,
           const cv::Scalar& colour, int width = 1) {
    cv::putText(image, text, at, cv::FONT_HERSHEY_SIMPLEX, size, colour, width, cv::LINE_AA);
}

double nice_step(double range, int parts) {
    const double raw = range / parts, power = std::pow(10, std::floor(std::log10(raw)));
    for (double k : {1.0, 2.0, 5.0})
        if (k * power >= raw)
            return k * power;
    return 10 * power;
}

}  // namespace

void draw_chart(cv::Mat& image, const cv::Rect& area, const std::string& title,
                const std::vector<double>& t, const std::vector<Series>& series) {
    const cv::Rect plot(area.x + 58, area.y + 30, area.width - 70, area.height - 84);
    write(image, title, {plot.x, area.y + 18}, 0.5, INK);
    if (t.empty())
        return;
    double low = 1e18, high = -1e18;
    for (const Series& s : series)
        for (double y : s.y)
            if (std::isfinite(y)) {
                low = std::min(low, y);
                high = std::max(high, y);
            }
    if (low > high)
        low = 0, high = 1000;
    const double middle = (low + high) / 2, half = std::max((high - low) * 0.56, 5.0);
    low = middle - half;
    high = middle + half;
    const double t0 = t.front(), t1 = std::max(t.back(), t0 + 0.5);
    auto px = [&](double time, double y) {
        return cv::Point(plot.x + static_cast<int>((time - t0) / (t1 - t0) * plot.width),
                         plot.y + static_cast<int>((high - y) / (high - low) * plot.height));
    };
    for (double step = nice_step(high - low, 6), y = std::ceil(low / step) * step; y <= high;
         y += step) {
        cv::line(image, px(t0, y), px(t1, y), LIGHT);
        write(image, format("%5g", std::nearbyint(y * 100) / 100), {area.x + 8, px(t0, y).y + 4},
              0.4, GREY);
    }
    for (double step = nice_step(t1 - t0, 8), x = std::ceil(t0 / step) * step; x <= t1; x += step)
        write(image, format("%g s", x), {px(x, low).x - 8, plot.y + plot.height + 16}, 0.4, GREY);
    cv::rectangle(image, plot, GREY);
    int legend = plot.x;
    for (const Series& s : series) {
        cv::Point before;
        bool have = false;
        for (size_t i = 0; i < t.size() && i < s.y.size(); ++i) {
            const bool ok = std::isfinite(s.y[i]);
            const cv::Point now = ok ? px(t[i], s.y[i]) : cv::Point();
            if (ok && s.dots)
                cv::circle(image, now, s.width, s.colour, cv::FILLED, cv::LINE_AA);
            else if (ok && have)
                cv::line(image, before, now, s.colour, s.width, cv::LINE_AA);
            before = now;
            have = ok;
        }
        const int y = plot.y + plot.height + 38;
        cv::line(image, {legend, y - 4}, {legend + 18, y - 4}, s.colour, 3, cv::LINE_AA);
        write(image, s.name, {legend + 24, y}, 0.42, INK);
        legend +=
            34 + cv::getTextSize(s.name, cv::FONT_HERSHEY_SIMPLEX, 0.42, 1, nullptr).width + 14;
    }
}

void View::push(const HeightMsg& msg, const Measurement& m, const Frame& f) {
    std::lock_guard<std::mutex> guard(lock_);
    samples_.push_back({f.t_s, msg.raw_valid ? msg.raw_mm : NaN, msg.filt_valid ? msg.filt_mm : NaN,
                        f.truth_mm, msg.hand_mode && msg.hand_valid ? msg.hand_mm : NaN,
                        msg.hand_mode ? msg.hand_target_mm : NaN, msg.bridged});
    while (samples_.back().t - samples_.front().t > SECONDS)
        samples_.pop_front();
    msg_ = msg;
    m_ = m;
    image_ = f.image;
}

cv::Mat View::draw(const VisionCore& core) const {
    std::vector<Sample> samples;
    HeightMsg msg;
    Measurement m;
    cv::Mat picture;
    {
        std::lock_guard<std::mutex> guard(lock_);
        samples.assign(samples_.begin(), samples_.end());
        msg = msg_;
        m = m_;
        picture = image_.clone();
    }
    cv::Mat window(720, 1280, CV_8UC3, WHITE);
    if (picture.empty()) {
        write(window, "waiting for the first picture", {480, 360}, 0.7, INK);
        return window;
    }

    // What M2 looks at and what it found, drawn into the camera's picture before it is turned.
    const Band &strip = c_.geometry.ball_strip, &marks = c_.geometry.mark_band,
               &zone = c_.hand.zone;
    const cv::Mat clean = picture.clone();
    auto box = [&](const Band& b, const cv::Scalar& colour) {
        cv::rectangle(picture, {b.x0, b.y0}, {b.x1 - 1, b.y1 - 1}, colour);
    };
    box(strip, GREEN);
    box(marks, cv::Scalar(0, 200, 220));
    if (msg.hand_mode)
        box(zone, VIOLET);
    auto across = [&](double col, int y0, int y1, const cv::Scalar& colour) {
        const int x = static_cast<int>(std::lround(col));
        cv::line(picture, {x, y0}, {x, y1}, colour, 2);
    };
    if (m.seen.valid && !m.raw_valid)  // found, but without a height that can be trusted
        cv::circle(picture, cv::Point2d(m.seen.col, m.seen.row),
                   static_cast<int>(m.seen.diameter_px / 2) + 4, ORANGE, 2, cv::LINE_AA);
    if (m.raw_valid)
        across(m.col, strip.y0 - 8, strip.y1 + 8, GREEN);
    if (msg.hand_mode && m.hand.box.area() > 0) {
        cv::rectangle(picture, m.hand.box, m.hand.valid || m.hand.seen ? VIOLET : RED, 2);
        if (m.hand.valid || m.hand.seen)
            across(m.hand.col, strip.y1, m.hand.box.y + 40, VIOLET);
    }
    if (msg.hand_mode && std::isfinite(msg.hand_target_mm) && core.calibration())
        across(core.calibration()->to_column(msg.hand_target_mm), strip.y0 - 14, strip.y0 + 4, RED);
    // The marks found in this very picture: a black dot on each, with a white ring that also shows
    // it on something dark, and its number from the bottom.
    const std::vector<double> found = find_marks(clean, marks, c_.detection.mark_threshold);
    const int mark_row = (marks.y0 + marks.y1) / 2, width = picture.cols;
    for (double col : found) {
        const cv::Point at(static_cast<int>(std::lround(col)), mark_row);
        cv::circle(picture, at, 6, WHITE, cv::FILLED, cv::LINE_AA);
        cv::circle(picture, at, 4, BLACK, cv::FILLED, cv::LINE_AA);
    }
    cv::rotate(picture, picture, cv::ROTATE_90_COUNTERCLOCKWISE);  // the bottom grille is down now
    for (size_t i = 0; i < found.size(); ++i) {
        const cv::Point at(std::max(0, mark_row - 58),
                           width - 1 - static_cast<int>(std::lround(found[i])) + 5);
        write(picture, std::to_string(i + 1), at, 0.45, BLACK, 4);
        write(picture, std::to_string(i + 1), at, 0.45, WHITE);
    }
    const cv::Rect place(16, 48, 480, 640);
    if (picture.size() != place.size())
        cv::resize(picture, picture, place.size());
    picture.copyTo(window(place));
    write(window, "M2 camera", {16, 32}, 0.6, INK);

    const int x = 530;
    const bool only_seen = !core.calibrated() && m.seen.valid;
    write(window,
          msg.filt_valid ? format("ball %.0f mm", msg.filt_mm)
          : only_seen    ? "ball seen"
                         : "ball: no valid height",
          {x, 50}, 1.0,
          msg.filt_valid ? BLUE
          : only_seen    ? ORANGE
                         : RED,
          2);
    if (msg.hand_mode) {
        write(window, msg.hand_valid ? format("hand %.0f mm", msg.hand_mm) : msg.hand_reason,
              {x + 400, 50}, msg.hand_valid ? 1.0 : 0.6,
              msg.hand_valid || m.hand.seen ? VIOLET : RED, msg.hand_valid ? 2 : 1);
    } else {
        write(window, "hand mode off", {x + 400, 50}, 0.6, GREY);
    }
    write(window,
          format("fps %.1f   processing %.1f ms   calibration %s   %s%s", msg.fps, m.proc_ms,
                 core.calibrated() ? "ok" : "NOT OK",
                 msg.raw_valid ? "raw valid" : ("raw invalid: " + msg.reason).c_str(),
                 msg.bridged ? "   BRIDGED" : ""),
          {x, 84}, 0.48, INK);
    const size_t expected = c_.geometry.mark_heights_mm.size();
    write(window,
          format("marks now: %d of %d", static_cast<int>(found.size()), static_cast<int>(expected)),
          {x, 106}, 0.48, found.size() == expected ? GREEN : RED);
    if (!core.calibrated() && !core.calibration_result().empty())
        write(window, "last calibration: " + core.calibration_result(), {x + 200, 106}, 0.48, RED);

    std::vector<double> t;
    std::vector<Series> lines = {{"true (synthetic)", GREY, {}, false, 5},
                                 {"raw", ORANGE, {}, true, 2},
                                 {"filtered", BLUE, {}, false, 2},
                                 {"bridged", RED, {}, true, 3}};
    if (msg.hand_mode) {
        lines.push_back({"hand", VIOLET, {}, true, 2});
        lines.push_back({"target", RED, {}, false, 1});
    }
    bool truth = false;
    for (const Sample& s : samples) {
        t.push_back(s.t);
        truth = truth || std::isfinite(s.truth);
        const double values[] = {s.truth, s.raw,   s.filtered, s.bridged ? s.filtered : NaN,
                                 s.hand,  s.target};
        for (size_t i = 0; i < lines.size(); ++i)
            lines[i].y.push_back(values[i]);
    }
    if (!truth)
        lines.erase(lines.begin());
    draw_chart(window, {x - 20, 118, 760, 560}, "height, mm", t, lines);
    write(window,
          "q quit   h hand mode   c calibrate   b learn empty background   + - threshold   s save "
          "picture",
          {x, 704}, 0.45, GREY);
    return window;
}

void View::run(VisionCore& core, const std::function<bool()>& done) {
    const std::string title = "M2 - vision and height estimation";
    cv::namedWindow(title, cv::WINDOW_AUTOSIZE);
    while (!done()) {
        cv::imshow(title, draw(core));
        const int key = cv::waitKey(30) & 255;
        if (key == 'q' || key == 27 || cv::getWindowProperty(title, cv::WND_PROP_VISIBLE) < 1)
            break;
        if (key == 'h')
            core.set_hand_mode(!core.hand_mode());
        if (key == 'c')
            core.recalibrate();
        if (key == 'b')
            core.learn_background();
        if (key == '+' || key == '=' || key == '-') {
            const double threshold = core.params()["threshold"] + (key == '-' ? -5 : 5);
            std::printf("threshold %g\n",
                        core.set_param("threshold", std::clamp(threshold, 30.0, 250.0)));
        }
        if (key == 's') {
            std::lock_guard<std::mutex> guard(lock_);
            const fs::path file = module_path("reports/generated/picture_" + time_stamp() + ".png");
            fs::create_directories(file.parent_path());
            cv::imwrite(file.string(), image_);
            std::printf("saved %s\n", file.string().c_str());
        }
        std::fflush(stdout);
    }
    cv::destroyAllWindows();
}

}  // namespace m2
