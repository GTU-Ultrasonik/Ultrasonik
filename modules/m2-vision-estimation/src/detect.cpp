#include "detect.hpp"

#include <algorithm>
#include <opencv2/imgproc.hpp>
#if __has_include(<opencv2/geometry.hpp>)  // OpenCV 5 keeps the contour measures there
#include <opencv2/geometry.hpp>
#endif

namespace m2 {

namespace {
constexpr int DARKEST_BALL = 70;
}  // namespace

cv::Mat crop(const cv::Mat& image, const Band& b) {
    if (b.y1 > image.rows || b.x1 > image.cols)
        throw Error(format("the picture is %d x %d, but the settings need at least %d x %d",
                           image.cols, image.rows, b.x1, b.y1));
    return image(cv::Range(b.y0, b.y1), cv::Range(b.x0, b.x1));
}

BallDetector::BallDetector(const Config& c)
    : threshold(c.detection.threshold),
      strip_(c.geometry.ball_strip),
      area_min_(c.detection.area_min_ratio),
      area_max_(c.detection.area_max_ratio),
      circularity_min_(c.detection.circularity_min) {
    const int k = std::max(1, c.detection.open_kernel_px);
    kernel_ = cv::getStructuringElement(cv::MORPH_ELLIPSE, {k, k});
}

Detection BallDetector::detect(const cv::Mat& image) const {
    const cv::Mat strip = crop(image, strip_);
    cv::Mat white(strip.size(), CV_8U);
    for (int y = 0; y < strip.rows; ++y) {
        const uchar* in = strip.ptr<uchar>(y);
        uchar* out = white.ptr<uchar>(y);
        for (int x = 0; x < strip.cols; ++x, in += 3)
            out[x] = std::min({in[0], in[1], in[2]});
    }
    // A low threshold finds a ball in weak light, but bright glare next to the ball grows together
    // with it; then a higher threshold separates the two. In weak light the ball is below them all.
    Detection d;
    for (int step : {0, 40, 80, -30, -60}) {
        d = search(white, std::clamp(threshold + step, DARKEST_BALL, 250));
        if (d.reason != "no ball")
            return d;
    }
    // Reflections are long bright lines along the tube and may cross the ball. They are taken away,
    // and the gaps that they leave in the ball are closed again.
    static const cv::Mat along = cv::getStructuringElement(cv::MORPH_RECT, {45, 1});
    static const cv::Mat gap = cv::getStructuringElement(cv::MORPH_ELLIPSE, {7, 7});
    cv::Mat lines;
    cv::morphologyEx(white, lines, cv::MORPH_OPEN, along);
    cv::Mat without = white - lines;
    cv::morphologyEx(without, without, cv::MORPH_CLOSE, gap);
    for (int level : {100, 70}) {
        d = search(without, level);
        if (d.reason != "no ball")
            break;
    }
    return d;
}

Detection BallDetector::search(const cv::Mat& white, int level) const {
    cv::Mat mask;
    cv::threshold(white, mask, level, 255, cv::THRESH_BINARY);
    cv::morphologyEx(mask, mask, cv::MORPH_OPEN, kernel_);
    std::vector<std::vector<cv::Point>> contours, balls;
    cv::findContours(mask, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_NONE);

    const double expected = PI * expected_diameter_px * expected_diameter_px / 4;
    for (const auto& contour : contours) {
        const double area = cv::contourArea(contour), around = cv::arcLength(contour, true);
        if (area < area_min_ * expected || area > area_max_ * expected || around <= 0)
            continue;
        const cv::Rect box = cv::boundingRect(contour);
        // A moving ball is blurred along the tube, so a longer shape is allowed that way.
        const double aspect = static_cast<double>(box.width) / box.height;
        if (4 * PI * area / (around * around) < circularity_min_ || aspect < 0.6 || aspect > 2.0)
            continue;
        balls.push_back(contour);
    }
    Detection d;
    if (balls.size() != 1) {
        d.reason = balls.empty() ? "no ball" : "ambiguous";
        return d;
    }

    const cv::Rect box = cv::boundingRect(balls[0]);
    cv::Mat inside = cv::Mat::zeros(box.size(), CV_8U);
    cv::drawContours(inside, balls, 0, 255, cv::FILLED, cv::LINE_8, cv::noArray(), INT_MAX,
                     -box.tl());
    double sum = 0, sum_x = 0, sum_y = 0;
    for (int y = 0; y < box.height; ++y)
        for (int x = 0; x < box.width; ++x)
            if (inside.at<uchar>(y, x)) {
                const double w = std::max(white.at<uchar>(box.y + y, box.x + x) - level * 0.5, 0.0);
                sum += w;
                sum_x += w * (box.x + x);
                sum_y += w * (box.y + y);
            }
    if (sum <= 0) {
        d.reason = "no ball";
        return d;
    }
    d.valid = true;
    d.col = sum_x / sum + strip_.x0;
    d.row = sum_y / sum + strip_.y0;
    d.diameter_px = box.height;
    return d;
}

namespace {
// Tape of 1 to 3 cm is 5 to 16 px high; the marks are about 50 px apart. Wider things (a yellow
// wall) are no marks, and pieces that are closer together than NEAREST_MARK_PX are one mark.
constexpr int WIDEST_MARK_PX = 30, NEAREST_MARK_PX = 12;
}  // namespace

// The marks are found by their colour: yellow has much red and green but little blue. A black, grey
// or white thing has as much of all three, however bright it is, so the light may change.
std::vector<double> find_marks(const cv::Mat& image, const Band& band, int yellow_min) {
    const cv::Mat part = crop(image, band);
    const int n = part.cols;
    std::vector<double> p(static_cast<size_t>(n), 0.0);
    for (int y = 0; y < part.rows; ++y) {
        const uchar* in = part.ptr<uchar>(y);
        for (int x = 0; x < n; ++x, in += 3)
            p[static_cast<size_t>(x)] += std::min(in[1], in[2]) - in[0];
    }
    for (double& v : p)
        v = std::max(0.0, v / part.rows);

    struct Piece {
        int first, end;
    };
    std::vector<Piece> pieces;
    for (int i = 0; i < n; ++i) {
        if (p[static_cast<size_t>(i)] <= yellow_min)
            continue;
        if (!pieces.empty() && i - pieces.back().end < NEAREST_MARK_PX)
            pieces.back().end = i + 1;
        else
            pieces.push_back({i, i + 1});
    }
    std::vector<double> columns;
    for (const Piece& m : pieces) {
        if (m.end - m.first > WIDEST_MARK_PX)
            continue;
        double sum = 0, sum_x = 0;
        for (int x = std::max(0, m.first - 1); x < std::min(n, m.end + 1); ++x) {  // soft edges
            sum += p[static_cast<size_t>(x)];
            sum_x += p[static_cast<size_t>(x)] * x;
        }
        columns.push_back(sum_x / sum + band.x0);
    }
    return columns;
}

}  // namespace m2
