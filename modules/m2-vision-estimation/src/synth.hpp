// Synthetic video with a known ball (and hand) position in every frame.
//
// Draws what the rig's camera sees, turned by 90 degrees: the tube as a horizontal strip (left =
// bottom grille, 0 mm), the marks every 100 mm, the white ball and, if wanted, a hand beside the
// tube, through a pinhole camera. The ball's centre is 23 mm behind the marks and is drawn with
// that parallax, so the calibration's correction is really tested.
//
// Disturbances: sensor noise, MJPG compression, motion blur, glare on the acrylic, a flickering LED
// display, frames without a ball, a camera that is moved, a low frame rate, jitter of the capture
// time and a known camera delay (the frame shows the scene as it was `delay_s` earlier).
#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include <opencv2/core.hpp>

#include "common.hpp"

namespace m2 {

using Path = std::function<double(double)>;  // height in mm at a time in s

Path hold_path(double h = 500);
Path wave_path(double centre = 500, double amplitude = 150, double frequency = 0.5);
// A ball moved by the controller: a damped second-order answer, not a jump.
Path step_path(double from = 300, double to = 500, double at = 3, double wn = 2.5,
               double zeta = 0.6);

struct SynthCamera {
    int width = 640, height = 480;
    double f_px = 460;           // focal length
    double cx = 320;             // principal column
    double axis_mm = 500;        // height on the optical axis
    double marks_dist_mm = 800;  // camera to the tube's front (marks)
    double ball_behind_mm = 23;
    double tube_row = 240;

    double col_of_mark(double h) const { return cx + f_px * (h - axis_mm) / marks_dist_mm; }
    double col_of_ball(double h) const {
        return cx + f_px * (h - axis_mm) / (marks_dist_mm + ball_behind_mm);
    }
    double ball_px(double mm) const { return mm * f_px / (marks_dist_mm + ball_behind_mm); }
};

struct SynthHand {
    Path path;  // height of the middle of the hand; empty = no hand
    double from_s = 0, to_s = 1e9;
    double gap_mm = 60;  // from the tube's axis to the fingertips
    double thickness_mm = 32;
    double slope = 0.12;  // the arm rises or falls by this share of its length
    double level = 150;   // brightness of the skin
};

struct Scenario {
    Path ball = hold_path();
    double duration_s = 10, fps = 60;
    unsigned seed = 1;
    double noise_sigma = 6;  // grey levels
    double exposure_s = 0.004;
    double delay_s = 0.030;  // the image shows the scene this long before the capture time
    double jitter_s = 0.0005;
    bool glare = false, flicker = false, no_ball = false, no_marks = false;
    std::vector<std::pair<int, int>> drops;  // first frame and number of frames without a ball
    double shift_x = 0, shift_y = 0, shift_from_s = 0;  // the camera is moved by so many px
    double ball_level = 235;
    int jpeg_quality = 85;   // 0 = off
    double mark_mm = 5;      // height of the tape marks
    double patch_level = 0;  // a grey thing in the background beside the tube; 0 = none
    double floor_level = 0;  // a bright floor below the tube; 0 = none
    SynthCamera camera;
    SynthHand hand;
    bool ball_follows = false;  // the ball flies to the target that hand mode sends (no rig needed)
};

struct SynthFrame {
    cv::Mat image;
    int frame_no = 0;
    double t_s = 0;
    double truth_mm = 0;  // ball at the capture time
    double seen_mm = 0;   // ball in the picture
    bool has_ball = true;
    double hand_mm = NaN;  // hand in the picture; NaN when there is none
};

class Synth {
public:
    explicit Synth(Scenario scenario);
    int frames() const { return static_cast<int>(std::lround(sc_.duration_s * sc_.fps)); }
    SynthFrame next();  // one after the other; goes on after frames()
    const Scenario& scenario() const { return sc_; }
    // The target of the ball for `ball_follows`.
    std::shared_ptr<std::atomic<double>> target = std::make_shared<std::atomic<double>>(500.0);

private:
    void draw_marks(cv::Mat& image, double dx, double dy) const;
    void draw_ball(cv::Mat& image, double t, double dx, double dy) const;
    void draw_hand(cv::Mat& image, double height_mm, double dx, double dy) const;
    void draw_display(cv::Mat& image, double t, int frame_no) const;

    Scenario sc_;
    cv::RNG rng_;
    cv::Mat base_;
    std::vector<cv::Mat> noise_;
    int row0_, row1_, next_ = 0;
};

// A scenario from a command line text; throws Error with the list of options.
Scenario scenario_from(const std::string& spec, double duration_s);
extern const char* const SCENARIO_HELP;

}  // namespace m2
