#include "pipeline.hpp"

#include <algorithm>
#include <cstdio>

namespace m2 {

// --- Processing ----------------------------------------------------------------------------------

VisionCore::VisionCore(const Config& config, std::optional<Calibration> calibration,
                       bool save_calibration)
    : c_(config),
      ball_(config),
      hand_(config),
      plausible_(config),
      fps_(config.checks.fps_window_s, config.checks.fps_min_span_s),
      estimator_(config.estimator),
      save_(save_calibration) {
    params_ = {{"threshold", config.detection.threshold},
               {"filter_strength", config.estimator.filter_strength}};
    if (calibration)
        use(*calibration);  // still checked against the marks of the first frame
}

void VisionCore::use(const Calibration& calibration) {
    cal_ = calibration;
    const double middle = 0.5 * (c_.geometry.ball_strip.x0 + c_.geometry.ball_strip.x1);
    ball_.expected_diameter_px = c_.geometry.ball_diameter_mm * cal_->ball_px_per_mm(middle);
}

double VisionCore::set_param(const std::string& name, double value) {
    std::lock_guard<std::mutex> guard(lock_);
    if (name == "threshold")
        value = std::nearbyint(value);
    params_[name] = new_params_[name] = value;
    return value;
}

std::map<std::string, double> VisionCore::params() const {
    std::lock_guard<std::mutex> guard(lock_);
    return params_;
}

std::map<std::string, int> VisionCore::invalid_reasons() const {
    std::lock_guard<std::mutex> guard(lock_);
    return invalid_;
}

std::string VisionCore::calibration_result() const {
    std::lock_guard<std::mutex> guard(lock_);
    return cal_result_;
}

void VisionCore::calibrate(const cv::Mat& image) {
    std::string problem;
    try {
        use(Calibration::fit(find_marks(image, c_.geometry.mark_band, c_.detection.mark_threshold),
                             c_));
        cal_ok_ = true;
        moved_ = false;
        plausible_.reset();
        estimator_.reset();
        if (save_)
            cal_->save(c_.calibration_file);
    } catch (const Error& error) {
        cal_ok_ = false;
        problem = error.what();
    }
    {
        std::lock_guard<std::mutex> guard(lock_);
        cal_result_ = problem;
    }
    ++calibrations_;
}

void VisionCore::check_marks(const cv::Mat& image, bool wanted) {
    if (wanted || !cal_) {
        calibrate(image);
        return;
    }
    const auto found = find_marks(image, c_.geometry.mark_band, c_.detection.mark_threshold);
    if (cal_->moved_px(found) > c_.checks.mark_tolerance_px)
        moved_ = true;  // until a new calibration
    cal_ok_ = !moved_;
}

Measurement VisionCore::measure(const Frame& f) {
    const double start = now_s();
    {
        std::lock_guard<std::mutex> guard(lock_);
        for (const auto& [name, value] : new_params_)
            if (name == "threshold")
                ball_.threshold = static_cast<int>(value);
            else if (name == "filter_strength")
                estimator_.set_strength(value);
        new_params_.clear();
    }
    const bool wanted = recalibrate_wanted_.exchange(false);
    if (wanted || f.t_s >= next_check_) {
        check_marks(f.image, wanted);
        // Without any calibration try again soon: the marks may only be covered for a moment.
        next_check_ = f.t_s + (cal_ ? c_.checks.mark_check_interval_s
                                    : std::min(1.0, c_.checks.mark_check_interval_s));
    }

    Measurement m;
    m.frame_no = f.frame_no;
    m.t_s = f.t_s;
    m.fps = fps_.update(f.t_s);
    const Detection ball = ball_.detect(f.image);
    m.seen = ball;
    if (ball.valid && cal_) {
        m.col = ball.col;
        m.raw_mm = cal_->to_height(ball.col);
        if (raw_hook)
            m.raw_mm = raw_hook(f.frame_no, m.raw_mm);
    }
    m.trusted = cal_ok_ && m.fps >= c_.checks.fps_floor;
    if (!cal_ok_)
        m.reason = moved_ ? "camera moved" : "not calibrated";
    else if (!m.trusted)
        m.reason = "low frame rate";
    else if (!ball.valid)
        m.reason = ball.reason;
    else
        m.reason = plausible_.check(f.frame_no, m.raw_mm);
    m.raw_valid = m.reason.empty();

    if (learn_wanted_.exchange(false))
        hand_.start_learning();
    m.hand_mode = hand_wanted_;
    if (hand_.learning()) {
        hand_.learn(f.image);
        m.hand.reason = "learning the background";
    } else if (m.hand_mode) {
        if (cal_ok_)
            m.hand = hand_.detect(f.image, *cal_);
        else {  // only to show it in the window; it never gives a target
            m.hand = hand_.detect(f.image, Calibration::rough(c_));
            m.hand.seen = m.hand.valid;
            m.hand.reason = m.hand.valid ? "hand seen, not calibrated" : m.hand.reason;
            m.hand.valid = false;
        }
    }

    if (!m.raw_valid) {
        std::lock_guard<std::mutex> guard(lock_);
        ++invalid_[m.reason];
    }
    m.proc_ms = (now_s() - start) * 1000;
    return m;
}

HeightMsg VisionCore::estimate(const Measurement& m) {
    Estimate e;
    try {
        if (estimator_hook)
            estimator_hook(m.frame_no);
        e = estimator_.step(m.frame_no, m.t_s,
                            m.raw_valid ? std::optional<double>(m.raw_mm) : std::nullopt);
        if (e.valid && !std::isfinite(e.h_mm))
            throw Error("the estimate is not a number");
    } catch (const std::exception&) {  // the raw height goes on
        ++estimator_errors;
        estimator_.reset();
        e = {};
    }
    HeightMsg msg;
    msg.frame_no = m.frame_no;
    msg.capture_us = static_cast<uint64_t>(std::max(0.0, std::nearbyint(m.t_s * 1e6)));
    msg.raw_mm = m.raw_mm;
    msg.raw_valid = m.raw_valid;
    msg.filt_mm = e.h_mm;
    msg.vel_mm_s = e.v_mm_s;
    msg.filt_valid = e.valid && m.trusted;
    msg.bridged = e.bridged && msg.filt_valid;
    msg.fps = m.fps;
    msg.reason = m.reason;
    msg.hand_mode = m.hand_mode;
    msg.hand_valid = m.hand.valid;
    msg.hand_mm = m.hand.height_mm;
    msg.hand_reason = m.hand.reason;
    return msg;
}

// --- The running program -------------------------------------------------------------------------

VisionApp::VisionApp(const Config& config, Source& source, VisionCore& core, Outputs outputs,
                     Watcher watcher)
    : c_(config),
      core_(core),
      out_(std::move(outputs)),
      watcher_(std::move(watcher)),
      follower_(config.hand),
      session_(random_session()),
      t0_(now_s()) {
    if (out_.command_port >= 0)
        commands_ = std::make_unique<UdpSocket>(c_.outputs.command_bind, out_.command_port);
    grabber_ = std::make_unique<Grabber>(source, slot_);
    threads_.emplace_back([this] { detect_loop(); });
    threads_.emplace_back([this] { send_loop(); });
    if (commands_)
        threads_.emplace_back([this] { command_loop(); });
}

void VisionApp::stop() {
    stop_ = true;
    if (grabber_)
        grabber_->stop();
    for (std::thread& thread : threads_)
        if (thread.joinable())
            thread.join();
}

void VisionApp::detect_loop() {
    while (!stop_) {
        std::optional<Frame> f = slot_.take(0.2);
        if (!f) {
            if (slot_.closed())
                break;
            continue;
        }
        Measurement m = core_.measure(*f);
        std::lock_guard<std::mutex> guard(queue_lock_);
        queue_.emplace_back(std::move(m), std::move(*f));
        if (queue_.size() > 8)  // sending is far faster; never let detection wait for it
            queue_.pop_front();
        queue_changed_.notify_one();
    }
    std::lock_guard<std::mutex> guard(queue_lock_);
    queue_closed_ = true;
    queue_changed_.notify_one();
}

void VisionApp::send_loop() {
    while (true) {
        std::unique_lock<std::mutex> guard(queue_lock_);
        queue_changed_.wait(guard, [this] { return queue_closed_ || !queue_.empty(); });
        if (queue_.empty())
            break;
        const auto [m, f] = std::move(queue_.front());
        queue_.pop_front();
        guard.unlock();

        HeightMsg msg = core_.estimate(m);
        ++seq_;
        if (out_.serial && !out_.serial->write(msg.frame(session_, seq_), 0.010))
            ++serial_dropped_;  // M3 does not read: M2 never waits for it
        follow_hand(m);
        msg.hand_target_mm = follower_.target_mm();
        if (!out_.udp.empty()) {
            const std::string text = msg.json(session_, t_ms(), seq_);
            for (const auto& [host, port] : out_.udp)
                socket_.send(text, host, port);
        }
        last_fps_ = msg.fps;
        ++frames_;
        if (watcher_)
            watcher_(msg, m, f);
    }
    finished_ = true;
}

void VisionApp::follow_hand(const Measurement& m) {
    if (m.hand_mode != following_mode_) {
        following_mode_ = m.hand_mode;
        follower_.reset();
        if (following_mode_ && out_.hand_targets)  // no wave while the hand gives the height
            socket_.send(write_mode(session_, t_ms(), ++request_, "hold"), c_.hand.host,
                         c_.hand.port);
    }
    if (!m.hand_mode)
        return;
    const std::optional<double> target = follower_.step(m.t_s, m.hand);
    if (!target)
        return;
    if (out_.ball_target)
        *out_.ball_target = *target;
    if (out_.hand_targets)
        socket_.send(write_set(session_, t_ms(), ++request_, "centre_mm", std::nearbyint(*target)),
                     c_.hand.host, c_.hand.port);
}

void VisionApp::command_loop() {
    std::string datagram;
    Peer from;
    while (!stop_)
        if (commands_->receive(datagram, 0.1, &from))
            commands_->send(answer(datagram), from);
}

std::string VisionApp::answer(const std::string& datagram) {
    const Command command = read_command(datagram);
    const auto key = std::make_pair(command.session, command.request_id);
    if (const auto known = acks_.find(key); command.request_id >= 0 && known != acks_.end())
        return known->second;  // asked again: the same answer, not carried out twice

    Ack ack;
    if (!command.problem.empty()) {
        ack.reason = command.problem;
    } else if (command.param == "hand_follow") {
        core_.set_hand_mode(command.value != 0);
        ack.ok = true;
        ack.applied = command.value;
    } else if (command.cmd == "set") {
        ack.ok = true;
        ack.applied = core_.set_param(command.param, command.value);
    } else {  // recalibrate: done with the next frame by the detection thread
        const int before = core_.calibrations();
        core_.recalibrate();
        const double end = now_s() + 0.15;
        while (core_.calibrations() == before && now_s() < end)
            sleep_until(now_s() + 0.002);
        ack.detail =
            core_.calibrations() == before ? "no frame within 150 ms" : core_.calibration_result();
        ack.ok = ack.detail.empty();
        if (!ack.ok)
            ack.reason = "wrong_state";
    }
    const std::string text = write_ack(command, ack, session_, t_ms());
    if (command.request_id >= 0) {
        if (acks_.size() > 200)
            acks_.clear();
        acks_[key] = text;
    }
    return text;
}

}  // namespace m2
