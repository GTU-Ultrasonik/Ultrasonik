// Checks on the raw height, the frame rate, and the height estimator.
//
// Plausibility: a reading outside the tube, or a jump the ball cannot make between two frames, is
// rejected. If the ball really is somewhere else, a few consistent readings in a row are accepted
// as the new position.
//
// Estimator: a Kalman filter with two states (height, velocity) on the real capture times. Readings
// far from the prediction are rejected (gate); gaps of up to 5 frames and 80 ms are bridged by
// prediction and flagged; after a longer gap the output is invalid and the filter starts again.
// The result is moved forward by the camera delay.
//
// Strength 0..1 trades smoothing against speed. One filter cannot do both: heavy smoothing on a
// still ball lags behind a moving one. So the same filter runs twice, an agile one and one with the
// chosen strength, and the output moves to the agile one when the two disagree by a few mm.
#pragma once
#include <deque>
#include <optional>

#include "config.hpp"

namespace m2 {

class Plausibility {
public:
    explicit Plausibility(const Config& config);
    std::string check(int64_t frame_no, double height_mm);  // "" when the reading is accepted
    void reset();

private:
    double low_, high_, jump_;
    int reacquire_;
    std::optional<double> last_;
    int64_t last_frame_ = 0;
    int pending_ = 0;  // consistent readings away from the last position
    double pending_mm_ = 0;
    int64_t pending_frame_ = 0;
};

class FpsMeter {  // frame rate from the capture times of the last second
public:
    FpsMeter(double window_s, double min_span_s) : window_(window_s), min_span_(min_span_s) {}
    double update(double t_s);

private:
    double window_, min_span_;
    std::deque<double> times_;
};

class Kalman2 {  // state: height (mm) and velocity (mm/s); noise: random acceleration
public:
    Kalman2(double accel_sigma, double meas_sigma)
        : qa(accel_sigma * accel_sigma), r_(meas_sigma * meas_sigma) {}
    void init(double t, double h);
    void predict(double t);
    void update(double h);
    double innovation(double h) const { return h - this->h; }
    double innovation_variance() const { return p00_ + r_; }

    double qa;
    double h = 0, v = 0;

private:
    double r_, t_ = 0;
    double p00_ = 1, p01_ = 0, p11_ = 1;
};

struct Estimate {
    double h_mm = NaN, v_mm_s = NaN;
    bool valid = false, bridged = false, gated = false;
};

class HeightEstimator {
public:
    explicit HeightEstimator(const Config::Estimator& settings);
    // One frame: the accepted raw height, or nothing when there is no usable reading.
    Estimate step(int64_t frame_no, double t_capture_s, std::optional<double> height_mm);
    void set_strength(double strength);  // takes effect at once
    double strength() const { return strength_; }
    void reset();

private:
    Estimate output(bool bridged, bool gated) const;

    Config::Estimator s_;
    double strength_ = 0, accel_smooth_ = 0;
    Kalman2 agile_{1, 1}, smooth_{1, 1};
    bool started_ = false;
    int readings_ = 0;
    double last_real_t_ = 0;
    int64_t last_real_frame_ = 0;
};

}  // namespace m2
