#include "hand.hpp"

#include <algorithm>
#include <opencv2/imgproc.hpp>
#if __has_include(<opencv2/geometry.hpp>)
#include <opencv2/geometry.hpp>
#endif

#include "detect.hpp"

namespace m2 {

namespace {
constexpr int LEARN_FRAMES = 30;
constexpr double LENGTH_TO_THICKNESS = 1.5;  // of the hand and arm inside the zone
constexpr int LOST_FRAMES = 6;  // the hand may be missed for a moment without starting again

// The median: the panel, because a hand covers only a small part of the zone.
int middle_grey(const cv::Mat& bright) {
    int count[256] = {};
    for (int y = 0; y < bright.rows; ++y) {
        const uchar* p = bright.ptr<uchar>(y);
        for (int x = 0; x < bright.cols; ++x)
            ++count[p[x]];
    }
    const int half = bright.rows * bright.cols / 2;
    int level = 0;
    for (int below = count[0]; below < half && level < 255;)
        below += count[++level];
    return level;
}
}  // namespace

HandDetector::HandDetector(const Config& c)
    : s_(c.hand), below_tube_(c.hand.zone.y0 >= c.geometry.ball_strip.y1) {
    if (!below_tube_ && s_.zone.y1 > c.geometry.ball_strip.y0)
        throw Error("the hand's zone must not overlap the ball's strip");
}

void HandDetector::start_learning() {
    to_learn_ = LEARN_FRAMES;
    sum_.release();
}

// The brightest channel, a little smoothed: skin is much brighter there than black cloth.
cv::Mat HandDetector::brightness(const cv::Mat& image) const {
    const cv::Mat zone = crop(image, s_.zone);
    cv::Mat out(zone.size(), CV_8U);
    for (int y = 0; y < zone.rows; ++y) {
        const uchar* in = zone.ptr<uchar>(y);
        uchar* to = out.ptr<uchar>(y);
        for (int x = 0; x < zone.cols; ++x, in += 3)
            to[x] = std::max({in[0], in[1], in[2]});
    }
    cv::blur(out, out, {3, 3});
    return out;
}

void HandDetector::learn(const cv::Mat& image) {
    if (to_learn_ <= 0)
        return;
    const cv::Mat now = brightness(image);
    if (sum_.empty())
        sum_ = cv::Mat::zeros(now.size(), CV_32F);
    cv::accumulate(now, sum_);
    if (--to_learn_ == 0)
        sum_.convertTo(background_, CV_8U, 1.0 / LEARN_FRAMES, s_.background_margin);
}

Hand HandDetector::detect(const cv::Mat& image, const Calibration& cal) const {
    const cv::Mat bright = brightness(image);
    // A lamp near the rig makes the black panel grey: the level goes up with it.
    cv::Mat mask = bright > std::max<double>(s_.threshold, middle_grey(bright) + s_.above_panel);
    if (!background_.empty())
        mask &= bright > background_;
    static const cv::Mat small = cv::getStructuringElement(cv::MORPH_ELLIPSE, {5, 5});
    static const cv::Mat gaps = cv::getStructuringElement(cv::MORPH_ELLIPSE, {9, 9});
    cv::morphologyEx(mask, mask, cv::MORPH_OPEN, small);  // specks
    cv::morphologyEx(mask, mask, cv::MORPH_CLOSE, gaps);  // shadows between the fingers

    const double px_per_mm = cal.ball_px_per_mm(cal.principal_col);
    std::vector<std::vector<cv::Point>> contours;
    cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
    // Every bright thing that is long enough is looked at: the biggest one may be the floor or a
    // wall. The answer is the biggest that has the thickness of a hand; when none has, the biggest
    // one, with the reason why it was not taken.
    Hand best;
    best.reason = "no hand";
    double best_area = 0;
    for (size_t i = 0; i < contours.size(); ++i) {
        const double area = cv::contourArea(contours[i]);
        if (cv::boundingRect(contours[i]).height < s_.width_min_mm * px_per_mm)
            continue;
        const Hand hand = measure(contours, static_cast<int>(i), cal, px_per_mm);
        if (hand.valid > best.valid || (hand.valid == best.valid && area > best_area)) {
            best = hand;
            best_area = area;
        }
    }
    return best;
}

Hand HandDetector::measure(const std::vector<std::vector<cv::Point>>& contours, int which,
                           const Calibration& cal, double px_per_mm) const {
    Hand hand;
    // The rows nearest to the tube are the fingers: the middle of each row's bright part.
    const cv::Rect box = cv::boundingRect(contours[static_cast<size_t>(which)]);
    cv::Mat shape = cv::Mat::zeros(box.size(), CV_8U);
    cv::drawContours(shape, contours, which, 255, cv::FILLED, cv::LINE_8, cv::noArray(), INT_MAX,
                     -box.tl());
    const int rows =
        std::min(box.height, std::max(3, static_cast<int>(std::lround(s_.tip_mm * px_per_mm))));
    std::vector<double> middles, widths;
    for (int k = 0; k < rows; ++k) {
        const uchar* p = shape.ptr<uchar>(below_tube_ ? k : box.height - 1 - k);
        int first = 0, last = box.width - 1;
        while (first < box.width && !p[first])
            ++first;
        while (last > first && !p[last])
            --last;
        if (first < box.width) {
            middles.push_back(0.5 * (first + last));
            widths.push_back(last - first + 1);
        }
    }
    hand.box = box + cv::Point(s_.zone.x0, s_.zone.y0);
    hand.col = median(middles) + box.x + s_.zone.x0;
    hand.thickness_mm = median(widths) / px_per_mm;
    hand.height_mm = cal.to_height(hand.col);
    if (hand.thickness_mm < s_.thickness_min_mm)
        hand.reason = "too thin for a hand";
    else if (hand.thickness_mm > s_.thickness_max_mm)
        hand.reason = "too thick: hold the hand flat, palm down";
    else if (box.x <= 1 || box.x + box.width >= s_.zone.x1 - s_.zone.x0 - 1)
        hand.reason = "floor or wall: reaches the end of the zone";
    else if (box.height < LENGTH_TO_THICKNESS * median(widths))
        hand.reason = "not long and flat like a hand";  // rows are the hand's length
    else
        hand.valid = true;
    return hand;
}

// --- Follower ------------------------------------------------------------------------------------

void HandFollower::reset() {
    seen_ = 0;
    following_ = false;
    sent_.reset();
}

std::optional<double> HandFollower::step(double t, const Hand& hand) {
    if (!hand.valid) {
        if (seen_ > 0 && t - last_t_ > LOST_FRAMES / 60.0) {
            seen_ = 0;
            following_ = false;  // the last target stays
        }
        return std::nullopt;
    }
    if (seen_ > 0 && std::fabs(hand.height_mm - last_hand_) > s_.jump_limit_mm) {
        seen_ = 0;
        following_ = false;
    }
    if (seen_ == 0)
        smooth_ = hand.height_mm;
    else
        smooth_ += (hand.height_mm - smooth_) * (1 - std::exp(-(t - last_t_) / s_.smooth_s));
    ++seen_;
    last_t_ = t;
    last_hand_ = hand.height_mm;
    if (seen_ < s_.acquire_frames)
        return std::nullopt;
    following_ = true;

    const double target = std::clamp(smooth_ + s_.offset_mm, s_.target_min_mm, s_.target_max_mm);
    const bool changed = !sent_ || std::fabs(target - *sent_) >= s_.deadband_mm;
    // Now and then the same target again, in case M4 has been restarted.
    if (sent_ && t - sent_t_ < (changed ? s_.send_interval_s : s_.repeat_s))
        return std::nullopt;
    if (changed)
        sent_ = target;
    sent_t_ = t;
    return sent_;
}

}  // namespace m2
