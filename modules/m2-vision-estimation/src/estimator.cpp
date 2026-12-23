#include "estimator.hpp"

#include <algorithm>

namespace m2 {

// --- Plausibility --------------------------------------------------------------------------------

Plausibility::Plausibility(const Config& c)
    : low_(c.geometry.tube_min_mm),
      high_(c.geometry.tube_max_mm),
      jump_(c.checks.jump_limit_mm),
      reacquire_(c.checks.reacquire_frames) {}

void Plausibility::reset() {
    last_.reset();
    pending_ = 0;
}

std::string Plausibility::check(int64_t frame_no, double h) {
    if (!std::isfinite(h) || h < low_ || h > high_)
        return "outside tube";
    const double frames = static_cast<double>(std::max<int64_t>(1, frame_no - last_frame_));
    if (!last_ || std::fabs(h - *last_) <= jump_ * frames) {
        last_ = h;
        last_frame_ = frame_no;
        pending_ = 0;
        return "";
    }
    const bool consistent =
        pending_ > 0 && frame_no - pending_frame_ == 1 && std::fabs(h - pending_mm_) <= jump_;
    pending_ = consistent ? pending_ + 1 : 1;
    pending_mm_ = h;
    pending_frame_ = frame_no;
    if (pending_ < reacquire_)
        return "jump";
    last_ = h;
    last_frame_ = frame_no;
    pending_ = 0;
    return "";
}

// --- Frame rate ----------------------------------------------------------------------------------

double FpsMeter::update(double t_s) {
    times_.push_back(t_s);
    while (t_s - times_.front() > window_)
        times_.pop_front();
    const double span = times_.back() - times_.front();
    return times_.size() < 2 || span < min_span_ ? 0
                                                 : static_cast<double>(times_.size() - 1) / span;
}

// --- Kalman filter -------------------------------------------------------------------------------

void Kalman2::init(double t, double height) {
    h = height;
    v = 0;
    p00_ = r_;
    p01_ = 0;
    p11_ = 1e6;
    t_ = t;
}

void Kalman2::predict(double t) {
    const double dt = t - t_;
    if (dt <= 0)
        return;
    h += v * dt;
    p00_ += dt * (2 * p01_ + dt * p11_) + qa * dt * dt * dt * dt / 4;
    p01_ += dt * p11_ + qa * dt * dt * dt / 2;
    p11_ += qa * dt * dt;
    t_ = t;
}

void Kalman2::update(double height) {
    const double y = innovation(height), s = innovation_variance();
    const double k0 = p00_ / s, k1 = p01_ / s;
    h += k0 * y;
    v += k1 * y;
    p11_ -= k1 * p01_;
    p01_ -= k0 * p01_;
    p00_ -= k0 * p00_;
}

// --- Estimator -----------------------------------------------------------------------------------

HeightEstimator::HeightEstimator(const Config::Estimator& settings) : s_(settings) {
    set_strength(s_.filter_strength);
    reset();
}

void HeightEstimator::set_strength(double strength) {
    strength_ = std::clamp(strength, 0.0, 1.0);
    accel_smooth_ = s_.accel_agile_mm_s2 *
                    std::pow(s_.accel_smooth_min_mm_s2 / s_.accel_agile_mm_s2, strength_);
    smooth_.qa = accel_smooth_ * accel_smooth_;
}

void HeightEstimator::reset() {
    agile_ = Kalman2(s_.accel_agile_mm_s2, s_.meas_sigma_mm);
    smooth_ = Kalman2(accel_smooth_, s_.meas_sigma_mm);
    started_ = false;
    readings_ = 0;
}

Estimate HeightEstimator::output(bool bridged, bool gated) const {
    const double apart = std::fabs(smooth_.h - agile_.h);
    const double w = s_.blend_width_mm > 0
                         ? std::clamp((apart - s_.blend_start_mm) / s_.blend_width_mm, 0.0, 1.0)
                         : 1;
    const double h = (1 - w) * smooth_.h + w * agile_.h, v = (1 - w) * smooth_.v + w * agile_.v;
    // The height now, not at the moment the frame shows.
    return {h + v * s_.camera_delay_ms / 1000, v, readings_ >= s_.warmup_frames, bridged, gated};
}

Estimate HeightEstimator::step(int64_t frame_no, double t_capture_s, std::optional<double> height) {
    const double t = t_capture_s - s_.camera_delay_ms / 1000;  // the moment the frame shows
    if (started_ && (frame_no - last_real_frame_ - 1 > s_.bridge_max_frames ||
                     t - last_real_t_ > s_.bridge_max_s + 0.02))
        reset();  // also after frames the camera never delivered
    if (!started_) {
        if (!height)
            return {};
        agile_.init(t, *height);
        smooth_.init(t, *height);
        started_ = true;
        readings_ = 1;
        last_real_t_ = t;
        last_real_frame_ = frame_no;
        return output(false, false);
    }

    agile_.predict(t);
    smooth_.predict(t);
    const bool gated =
        height &&
        std::fabs(agile_.innovation(*height)) >
            std::max(s_.gate_min_mm, s_.gate_sigma * std::sqrt(agile_.innovation_variance()));
    if (height && !gated) {
        agile_.update(*height);
        smooth_.update(*height);
        ++readings_;
        last_real_t_ = t;
        last_real_frame_ = frame_no;
        return output(false, false);
    }

    // No reading: go on with the prediction while the gap is short.
    if (frame_no - last_real_frame_ <= s_.bridge_max_frames &&
        t - last_real_t_ <= s_.bridge_max_s && readings_ >= s_.warmup_frames)
        return output(true, gated);
    reset();
    Estimate none;
    none.gated = gated;
    return none;
}

}  // namespace m2
