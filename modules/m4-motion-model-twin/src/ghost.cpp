#include "ghost.hpp"

namespace m4 {

double velocity_from_heights(const std::deque<HeightSample>& samples) {
    if (samples.size() < 3)
        return 0;
    double mean_t = 0, mean_h = 0, spread = 0, together = 0;
    for (auto [t, h] : samples) {
        mean_t += t;
        mean_h += h;
    }
    mean_t /= samples.size();
    mean_h /= samples.size();
    for (auto [t, h] : samples) {
        spread += (t - mean_t) * (t - mean_t);
        together += (t - mean_t) * (h - mean_h);
    }
    return spread > 0 ? 1000 * together / spread : 0;
}

std::optional<double> GhostBall::update(const Status& status) {
    auto in_flight = [](const Status& s) {
        return s.state == "launch" || s.state == "run";
    };
    const long long now = status.header.t_ms;
    if (last_ && status.header.session != last_->header.session)
        last_.reset();  // the board restarted
    if (!last_ || !in_flight(*last_) || !in_flight(status)) {
        ball.reset();
        recent_.clear();
        drift_ = 0;
    }
    if (!in_flight(status)) {
        last_ = status;
        return {};
    }
    if (last_ && now <= last_->header.t_ms)
        return {};  // old or repeated message

    const double dt = last_ ? (now - last_->header.t_ms) / 1000.0 : 0;
    const bool silence = dt > config_.restart_after_s;
    if (silence)
        recent_.clear();
    if (status.height)
        recent_.push_back({now, *status.height});
    while (!recent_.empty() && recent_.front().first < now - 150)
        recent_.pop_front();

    if (ball && !silence) {
        // Both parts are needed: with the drift alone the ghost ball swings around the real one.
        const double time = config_.correction_time_s;
        const double gap = last_->height ? *last_->height - ball->height : 0;
        drift_ += gap / (time * time) * dt;
        ball->height += (drift_ + 2 * gap / time) * dt;
        const Blowers from{last_->bottom_rpm, last_->top_power};
        const Blowers to{status.bottom_rpm, last_->top_power};
        ball = advance_ball(model_, *ball, from, to, dt, config_.rig, config_.max_step_s);
        if (status.height && std::fabs(ball->height - *status.height) > config_.reset_gap)
            restart(status);
    } else {
        restart(status);
    }
    last_ = status;
    if (!ball)
        return {};
    return ball->height;
}

void GhostBall::restart(const Status& status) {
    if (!status.height)
        return ball.reset();
    ball = Ball{*status.height, velocity_from_heights(recent_),
                ball ? ball->top_effect : status.top_power,
                ball ? ball->bottom_effect : status.bottom_rpm};
    ++restarts;
}

}  // namespace m4
