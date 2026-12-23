// Hand mode: the ball goes to the height of a hand held beside the tube.
//
// The hand is held flat, palm down, on the side of the tube without the marks. The camera sees it
// from its edge: a bright bar across the picture, a few centimetres thick, on the black background.
// HandDetector takes the end of the bar that is nearest to the tube (the fingers) and gives the
// height of its middle; an arm that slopes up or down does not change it.
//
// HandFollower turns the hand's heights into targets for the ball:
//  - the ball starts to follow only after the hand has been seen for a moment;
//  - the height is smoothed, kept inside the allowed range, and sent only when it has changed;
//  - when the hand goes away, the last target stays (nothing is sent), so the ball stays there.
//
// The targets go to M4's trajectory program as its normal setting `centre_mm`. M4 makes a smooth
// path to each one and refuses what the ball cannot follow; all limits of M3 and M1 stay as they
// are.
#pragma once
#include <opencv2/core.hpp>
#include <optional>

#include "calibration.hpp"

namespace m2 {

struct Hand {
    bool valid = false;
    bool seen = false;  // a hand in the picture, but without a calibration, so not valid
    double height_mm = NaN;
    double col = NaN;           // middle of the fingers, column of the whole picture
    double thickness_mm = NaN;  // of the fingers
    cv::Rect box;               // in the whole picture
    std::string reason;
};

class HandDetector {
public:
    explicit HandDetector(const Config& config);
    Hand detect(const cv::Mat& image, const Calibration& calibration) const;

    // Learns what the empty zone looks like from the next pictures given to learn(): needed only
    // when the background is not black everywhere.
    void start_learning();
    bool learning() const { return to_learn_ > 0; }
    void learn(const cv::Mat& image);

private:
    cv::Mat brightness(const cv::Mat& image) const;
    Hand measure(const std::vector<std::vector<cv::Point>>& contours, int which,
                 const Calibration& cal, double px_per_mm) const;

    Config::Hand s_;
    bool below_tube_;  // the zone is below the tube in the picture (larger rows)
    int to_learn_ = 0;
    cv::Mat sum_, background_;
};

class HandFollower {
public:
    explicit HandFollower(const Config::Hand& settings) : s_(settings) {}
    // One frame; returns the target to send now, if any.
    std::optional<double> step(double t_s, const Hand& hand);
    void reset();
    double target_mm() const { return sent_ ? *sent_ : NaN; }  // the last one sent
    bool following() const { return following_; }

private:
    Config::Hand s_;
    int seen_ = 0;
    bool following_ = false;
    double last_t_ = 0, last_hand_ = 0, smooth_ = 0, sent_t_ = 0;
    std::optional<double> sent_;
};

}  // namespace m2
