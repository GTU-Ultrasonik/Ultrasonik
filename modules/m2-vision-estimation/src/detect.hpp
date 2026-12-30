// Finding the ball and the calibration marks in the picture.
//
// The camera is turned by 90 degrees: the column gives the height, the left edge is the bottom
// grille. Only a narrow strip around the tube is searched. The ball is white on black: "whiteness"
// is the smallest of the three colour channels, so coloured LEDs and their reflections never look
// like the ball. Threshold, a small opening (removes thin glare streaks), and the one contour that
// fits a ball of the expected size; its centre is weighted by brightness, which is finer than a
// pixel. No ball, or more than one candidate, makes the frame invalid.
#pragma once
#include <opencv2/core.hpp>

#include "config.hpp"

namespace m2 {

struct Detection {
    bool valid = false;
    double col = NaN, row = NaN;  // centre in the whole picture
    double diameter_px = NaN;
    std::string reason;
};

class BallDetector {
public:
    explicit BallDetector(const Config& config);
    Detection detect(const cv::Mat& image) const;

    int threshold;
    double expected_diameter_px = 22;

private:
    Detection search(const cv::Mat& white, int level) const;

    Band strip_;
    double area_min_, area_max_, circularity_min_;
    cv::Mat kernel_;
};

// Columns of the yellow calibration marks, left to right. yellow_min: how much weaker than red and
// green the blue must be, on average over the band (0 to 255).
std::vector<double> find_marks(const cv::Mat& image, const Band& band, int yellow_min);

// The part of the picture inside `band`; throws when the picture is too small for it.
cv::Mat crop(const cv::Mat& image, const Band& band);

}  // namespace m2
