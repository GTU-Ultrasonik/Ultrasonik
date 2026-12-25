#include "synth.hpp"

#include <algorithm>
#include <deque>
#include <map>
#include <mutex>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

namespace m2 {

Path hold_path(double h) {
    return [h](double) {
        return h;
    };
}

Path wave_path(double centre, double amplitude, double frequency) {
    return [=](double t) {
        return centre + amplitude * std::sin(2 * PI * frequency * t);
    };
}

Path step_path(double from, double to, double at, double wn, double zeta) {
    const double root = std::sqrt(1 - zeta * zeta), wd = wn * root;
    return [=](double t) {
        if (t < at)
            return from;
        const double s = t - at;
        const double rest =
            std::exp(-zeta * wn * s) * (std::cos(wd * s) + zeta / root * std::sin(wd * s));
        return from + (to - from) * (1 - rest);
    };
}

namespace {

// A ball that flies to a target that changes while it flies: the target moves at most 250 mm/s
// (M3's ramp), the ball answers like a controlled one. Remembers the last second.
Path following_path(std::shared_ptr<std::atomic<double>> target) {
    struct State {
        double t = -1, h = 500, v = 0, ramp = 500;
        std::deque<std::pair<double, double>> past;
    };
    auto s = std::make_shared<State>();
    return [s, target](double t) {
        const double dt = 0.002, wn = 5, zeta = 0.8;
        while (s->t < t) {
            s->ramp += std::clamp(target->load() - s->ramp, -250 * dt, 250 * dt);
            s->v += dt * (wn * wn * (s->ramp - s->h) - 2 * zeta * wn * s->v);
            s->h += dt * s->v;
            s->t += dt;
            s->past.emplace_back(s->t, s->h);
            if (s->past.size() > 500)
                s->past.pop_front();
        }
        const size_t back = static_cast<size_t>(std::max(0.0, std::floor((s->t - t) / dt)));
        return s->past.empty()
                   ? s->h
                   : s->past[s->past.size() - 1 - std::min(back, s->past.size() - 1)].second;
    };
}

// Share of a pixel that a disc covers, 0..1, with a soft edge.
double disc(double x, double y, double cx, double cy, double r) {
    return std::clamp(r + 0.5 - std::hypot(x - cx, y - cy), 0.0, 1.0);
}

void blend(cv::Vec3f& pixel, const cv::Vec3f& colour, double cover) {
    pixel = pixel * static_cast<float>(1 - cover) + colour * static_cast<float>(cover);
}

}  // namespace

Synth::Synth(Scenario scenario) : sc_(std::move(scenario)), rng_(sc_.seed * 7919u + 1) {
    if (sc_.ball_follows)
        sc_.ball = following_path(target);
    const SynthCamera& cam = sc_.camera;
    for (int i = 0; i < 8; ++i) {
        noise_.emplace_back(cam.height, cam.width, CV_32F);
        rng_.fill(noise_.back(), cv::RNG::NORMAL, 0, sc_.noise_sigma);
        cv::merge(std::vector<cv::Mat>(3, noise_.back()), noise_.back());
    }
    base_ = cv::Mat(cam.height, cam.width, CV_32FC3, cv::Scalar::all(14));
    const int row = static_cast<int>(cam.tube_row);
    row0_ = row - 13;  // inside of the tube: 46 mm, 26 px
    row1_ = row + 13;
    auto paint = [&](int y0, int y1, int x0, int x1, double level) {
        base_(cv::Range(y0, y1), cv::Range(x0, x1)) = cv::Scalar::all(level);
    };
    paint(row0_, row1_, 10, 630, 26);
    paint(row0_ - 2, row0_, 10, 630, 55);  // the walls
    paint(row1_, row1_ + 2, 10, 630, 55);
    paint(row0_ - 30, row0_ - 24, 10, 630, 20);
    if (sc_.floor_level > 0)
        paint(270, 480, 0, 68, sc_.floor_level);
    if (sc_.patch_level > 0)
        paint(330, 480, 150, 330, sc_.patch_level);
    if (sc_.glare) {
        paint(row0_ + 1, row0_ + 3, 380, 470, 250);  // a thin streak and a small spot
        for (int y = row1_ - 12; y < row1_ + 4; ++y)
            for (int x = 210; x < 230; ++x)
                base_.at<cv::Vec3f>(y, x) +=
                    cv::Vec3f::all(static_cast<float>(220 * disc(x, y, 220, row1_ - 4, 3)));
    }
}

void Synth::draw_marks(cv::Mat& image, double dx, double dy) const {
    const SynthCamera& cam = sc_.camera;
    const int y0 = static_cast<int>(std::lround(cam.tube_row - 34 + dy));
    const int y1 = static_cast<int>(std::lround(cam.tube_row - 22 + dy));
    const cv::Vec3f yellow(40, 220, 230);
    const double half = std::max(1.5, sc_.mark_mm * cam.f_px / cam.marks_dist_mm / 2);
    for (int h = 0; h <= 1000; h += 100) {
        const double u = cam.col_of_mark(h) + dx;  // soft edges
        for (int x = std::max(0, static_cast<int>(u - half) - 1);
             x <= std::min(cam.width - 1, static_cast<int>(u + half) + 2); ++x)
            if (const double cover = std::clamp(half + 0.5 - std::fabs(x - u), 0.0, 1.0); cover > 0)
                for (int y = y0; y < y1; ++y)
                    blend(image.at<cv::Vec3f>(y, x), yellow, cover);
    }
}

void Synth::draw_ball(cv::Mat& image, double t, double dx, double dy) const {
    const SynthCamera& cam = sc_.camera;
    const double r = cam.ball_px(20), cy = cam.tube_row + dy;
    constexpr int PARTS = 5;  // motion blur: the mean over the exposure
    double u[PARTS];
    for (int i = 0; i < PARTS; ++i)
        u[i] = cam.col_of_ball(
                   sc_.ball(t - sc_.delay_s + sc_.exposure_s * ((i + 0.5) / PARTS - 0.5))) +
               dx;
    const auto [left, right] = std::minmax_element(u, u + PARTS);
    const int x0 = std::max(0, static_cast<int>(std::floor(*left - r - 2)));
    const int x1 = std::min(cam.width, static_cast<int>(std::ceil(*right + r + 3)));
    for (int y = static_cast<int>(std::floor(cy - r - 2));
         y < static_cast<int>(std::ceil(cy + r + 3)); ++y)
        for (int x = x0; x < x1; ++x) {
            double cover = 0;
            for (double centre : u)
                cover += disc(x, y, centre, cy, r) / PARTS;
            if (cover > 0)
                blend(image.at<cv::Vec3f>(y, x), cv::Vec3f::all(static_cast<float>(sc_.ball_level)),
                      cover);
        }
}

// A flat hand, palm down, seen from its edge: four fingers next to each other look like one bar
// that gets thinner to its tip; behind it the back of the hand and the arm, which slopes.
void Synth::draw_hand(cv::Mat& image, double height_mm, double dx, double dy) const {
    const SynthCamera& cam = sc_.camera;
    const double tip = cam.tube_row + dy + cam.ball_px(sc_.hand.gap_mm);
    const double middle = cam.col_of_ball(height_mm) + dx;
    const double scale = cam.ball_px(1);
    for (int y = static_cast<int>(tip); y < cam.height; ++y) {
        const double along = (y - tip) / scale;                   // mm from the fingertips
        const double fingers = std::clamp(along / 12, 0.0, 1.0);  // round tips
        const double thick =
            sc_.hand.thickness_mm *
            (0.55 + 0.45 * fingers + 0.35 * std::clamp((along - 80) / 60, 0.0, 1.0));
        const double centre = middle + sc_.hand.slope * std::max(0.0, along - 90) * scale;
        const double half = thick * scale / 2;
        for (int x = std::max(0, static_cast<int>(centre - half - 2));
             x < std::min(cam.width, static_cast<int>(centre + half + 3)); ++x) {
            const double cover = std::clamp(half + 0.5 - std::fabs(x - centre), 0.0, 1.0);
            const double light =
                sc_.hand.level *
                (0.8 + 0.2 * (x - centre) / std::max(half, 1.0));  // lit from above
            if (cover > 0)
                blend(image.at<cv::Vec3f>(y, x),
                      cv::Vec3f(static_cast<float>(light * 0.62), static_cast<float>(light * 0.75),
                                static_cast<float>(light)),
                      cover);
        }
    }
}

void Synth::draw_display(cv::Mat& image, double t, int frame_no) const {
    image *= 1 + 0.12 * std::sin(2 * PI * 7 * t);  // ripple of the brightness
    const bool on = (frame_no / 3) % 2 == 0;
    for (int i = 0, x = 60; x < 600; ++i, x += 45)
        if (on != (i % 3 == 0)) {
            const cv::Scalar colour = i % 2 ? cv::Scalar(30, 30, 255) : cv::Scalar(40, 255, 40);
            image(cv::Range(row1_ + 8, row1_ + 14), cv::Range(x, x + 8)) = colour;
            image(cv::Range(row1_ + 2, row1_ + 5), cv::Range(x, x + 8)) =
                colour;  // mirrored on the tube
        }
}

SynthFrame Synth::next() {
    const int i = next_++;
    SynthFrame f;
    f.frame_no = i;
    f.t_s = i / sc_.fps + (i && sc_.jitter_s > 0 ? rng_.gaussian(sc_.jitter_s) : 0);
    f.has_ball = !sc_.no_ball;
    for (const auto& [first, count] : sc_.drops)
        f.has_ball = f.has_ball && (i < first || i >= first + count);
    const bool moved = f.t_s >= sc_.shift_from_s;
    const double dx = moved ? sc_.shift_x : 0, dy = moved ? sc_.shift_y : 0;
    const double shown = f.t_s - sc_.delay_s;

    cv::Mat image = base_.clone();
    if (!sc_.no_marks)
        draw_marks(image, dx, dy);
    if (f.has_ball)
        draw_ball(image, f.t_s, dx, dy);
    if (sc_.hand.path && shown >= sc_.hand.from_s && shown < sc_.hand.to_s) {
        f.hand_mm = sc_.hand.path(shown);
        draw_hand(image, f.hand_mm, dx, dy);
    }
    if (sc_.flicker)
        draw_display(image, f.t_s, i);
    image += noise_[static_cast<size_t>(i) % noise_.size()];
    image.convertTo(f.image, CV_8U);
    if (sc_.jpeg_quality > 0) {
        std::vector<uchar> bytes;
        cv::imencode(".jpg", f.image, bytes, {cv::IMWRITE_JPEG_QUALITY, sc_.jpeg_quality});
        f.image = cv::imdecode(bytes, cv::IMREAD_COLOR);
    }
    f.seen_mm = sc_.ball(shown);
    f.truth_mm = sc_.ball(f.t_s);
    return f;
}

// --- Scenario text -------------------------------------------------------------------------------

const char* const SCENARIO_HELP =
    "scenarios: hold | wave | step | slow | follow, then options with commas:\n"
    "  hold,h=700                      ball held at 700 mm\n"
    "  wave,h=400,amp=250,freq=1       centre and amplitude (mm), frequency (Hz)\n"
    "  step,from=200,to=800,at=2       from 200 to 800 mm at 2 s\n"
    "  wave,glare,flicker              light disturbances\n"
    "  hold,drop=3:0.5                 no ball from 3 s for 0.5 s (repeatable)\n"
    "  hold,noball / nomarks           no ball at all; no marks, so no calibration\n"
    "  wave,move=4                     the camera is moved by 8 px at 4 s\n"
    "  wave,fps=45 / noise=15 / delay=60   frame rate, sensor noise, camera delay (ms)\n"
    "  hold,hand                       a hand beside the tube moves slowly up and down\n"
    "  hold,hand=650                   a hand held at 650 mm\n"
    "  hold,hand,handamp=250,handfreq=0.2,handoff=8   size and speed of its motion; gone after 8 "
    "s\n"
    "  follow,hand                     the ball flies to the target of hand mode (use with "
    "--hand)\n";

Scenario scenario_from(const std::string& spec, double duration_s) {
    std::vector<std::string> parts;
    for (size_t at = 0; at <= spec.size();) {
        const size_t comma = std::min(spec.find(',', at), spec.size());
        parts.push_back(spec.substr(at, comma - at));
        at = comma + 1;
    }
    const std::string name = parts[0].empty() ? "wave" : parts[0];
    std::multimap<std::string, std::string> options;
    for (size_t i = 1; i < parts.size(); ++i) {
        const size_t eq = parts[i].find('=');
        options.emplace(parts[i].substr(0, eq),
                        eq == std::string::npos ? "" : parts[i].substr(eq + 1));
    }
    auto fail = [&](const std::string& why) {
        throw Error(why + " in '" + spec + "'\n" + SCENARIO_HELP);
    };
    auto to_num = [&](const std::string& text) {
        try {
            size_t used = 0;
            const double v = std::stod(text, &used);
            if (used == text.size())
                return v;
        } catch (const std::exception&) {
        }
        fail("'" + text + "' is not a number");
        return 0.0;
    };
    for (const auto& [key, value] : options) {
        static const std::vector<std::string> known = {
            "glare",   "flicker", "noball",  "h",        "amp",    "freq",  "from",
            "to",      "at",      "drop",    "move",     "fps",    "noise", "delay",
            "nomarks", "hand",    "handamp", "handfreq", "handoff"};
        if (std::find(known.begin(), known.end(), key) == known.end())
            fail("unknown option '" + key + "'");
    }
    auto has = [&](const char* key) {
        return options.count(key) > 0;
    };
    auto num = [&](const char* key, double fallback) {
        const auto range = options.equal_range(key);
        return range.first == range.second ? fallback : to_num(std::prev(range.second)->second);
    };

    Scenario s;
    s.duration_s = duration_s;
    if (name == "hold")
        s.ball = hold_path(num("h", 500));
    else if (name == "wave")
        s.ball = wave_path(num("h", 500), num("amp", 150), num("freq", 0.5));
    else if (name == "slow")
        s.ball = wave_path(num("h", 500), num("amp", 50), num("freq", 0.1));
    else if (name == "step")
        s.ball = step_path(num("from", 300), num("to", num("h", 500)), num("at", 3));
    else if (name == "follow")
        s.ball_follows = true;
    else
        fail("unknown scenario '" + name + "'");
    s.fps = num("fps", 60);
    if (s.fps < 1 || s.fps > 500)
        fail("fps must be 1 to 500");
    s.noise_sigma = num("noise", 6);
    s.delay_s = num("delay", 30) / 1000;
    s.glare = has("glare");
    s.flicker = has("flicker");
    s.no_ball = has("noball");
    s.no_marks = has("nomarks");
    const auto drops = options.equal_range("drop");
    for (auto it = drops.first; it != drops.second; ++it) {
        const size_t colon = it->second.find(':');
        const double at = to_num(it->second.substr(0, colon));
        const double length =
            colon == std::string::npos ? 0.1 : to_num(it->second.substr(colon + 1));
        s.drops.emplace_back(static_cast<int>(std::lround(at * s.fps)),
                             std::max(1, static_cast<int>(std::lround(length * s.fps))));
    }
    if (has("move")) {
        s.shift_x = 8;
        s.shift_from_s = num("move", 0);
    }
    if (has("hand")) {
        const std::string height = options.find("hand")->second;
        const double centre = height.empty() ? 500 : to_num(height);
        const double amplitude = num("handamp", height.empty() ? 200 : 0);
        s.hand.path = wave_path(centre, amplitude, num("handfreq", 0.1));
        s.hand.from_s = 1;
        s.hand.to_s = num("handoff", 1e9);
    }
    return s;
}

}  // namespace m2
