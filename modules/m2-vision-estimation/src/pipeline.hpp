// The M2 program: from a frame to one height message, and in hand mode to a target for M4.
//
// VisionCore is the processing without threads, clocks or sockets; the tests run it frame by frame:
//   measure(frame)   mark check, frame rate, detection, calibration, plausibility -> raw height;
//                    in hand mode also the hand
//   estimate(...)    Kalman estimator -> one HeightMsg; if the estimator fails, the raw height goes
//   on
//
// VisionApp runs it with threads: a grabber that keeps only the newest frame, a detection thread, a
// thread that estimates and sends (serial to M3, UDP to M5 and M4), and one that answers commands.
#pragma once
#include <functional>
#include <map>

#include "calibration.hpp"
#include "capture.hpp"
#include "detect.hpp"
#include "estimator.hpp"
#include "hand.hpp"
#include "messages.hpp"
#include "platform.hpp"

namespace m2 {

struct Measurement {
    uint32_t frame_no = 0;
    double t_s = 0;
    double raw_mm = NaN;
    bool raw_valid = false;
    std::string reason;
    double fps = 0;
    bool trusted = false;  // calibration and frame rate are fine
    double col = NaN;
    Detection seen;  // the ball in the picture, also without a calibration (then it has no height)
    double proc_ms = 0;
    bool hand_mode = false;
    Hand hand;
};

class VisionCore {
public:
    explicit VisionCore(const Config& config, std::optional<Calibration> calibration = std::nullopt,
                        bool save_calibration = false);

    Measurement measure(const Frame& frame);
    HeightMsg estimate(const Measurement& m);
    HeightMsg process(const Frame& frame) { return estimate(measure(frame)); }

    // From other threads; they take effect with the next frame.
    double set_param(const std::string& name, double value);  // returns the value in force
    void set_hand_mode(bool on) { hand_wanted_ = on; }
    bool hand_mode() const { return hand_wanted_; }
    void learn_background() { learn_wanted_ = true; }
    void recalibrate() { recalibrate_wanted_ = true; }
    int calibrations() const { return calibrations_; }  // attempts so far
    std::string calibration_result() const;             // "" when it worked, else the reason
    std::map<std::string, double> params() const;
    std::map<std::string, int> invalid_reasons() const;

    const std::optional<Calibration>& calibration() const { return cal_; }
    bool calibrated() const { return cal_ok_; }

    int estimator_errors = 0;
    // For the tests: change a raw reading before the checks, or make the estimator fail.
    std::function<double(uint32_t, double)> raw_hook;
    std::function<void(uint32_t)> estimator_hook;

private:
    void calibrate(const cv::Mat& image);
    void check_marks(const cv::Mat& image, bool wanted);
    void use(const Calibration& calibration);

    Config c_;
    BallDetector ball_;
    HandDetector hand_;
    Plausibility plausible_;
    FpsMeter fps_;
    HeightEstimator estimator_;
    std::optional<Calibration> cal_;
    bool save_, moved_ = false;
    std::atomic<bool> cal_ok_{false};
    double next_check_ = -1e9;

    std::atomic<bool> hand_wanted_{false}, learn_wanted_{false}, recalibrate_wanted_{false};
    std::atomic<int> calibrations_{0};
    mutable std::mutex lock_;  // guards the members below
    std::string cal_result_ = "not calibrated yet";
    std::map<std::string, double> params_, new_params_;
    std::map<std::string, int> invalid_;
};

struct Outputs {
    std::unique_ptr<SerialPort> serial;
    std::vector<std::pair<std::string, int>> udp;
    int command_port = -1;                             // -1 = no commands, 0 = any free port
    bool hand_targets = false;                         // send the targets of hand mode to M4
    std::shared_ptr<std::atomic<double>> ball_target;  // the synthetic ball that follows the hand
};

class VisionApp {
public:
    using Watcher = std::function<void(const HeightMsg&, const Measurement&, const Frame&)>;

    VisionApp(const Config& config, Source& source, VisionCore& core, Outputs outputs,
              Watcher watcher = {});
    ~VisionApp() { stop(); }
    void stop();
    bool finished() const { return finished_; }  // the source has ended and everything is sent

    uint32_t session() const { return session_; }
    int command_port() const { return commands_ ? commands_->port() : -1; }
    uint32_t skipped() const { return slot_.skipped(); }
    int frames() const { return frames_; }
    int serial_dropped() const { return serial_dropped_; }
    double last_fps() const { return last_fps_; }
    std::string answer(const std::string& datagram);  // the ack to one command

private:
    void detect_loop();
    void send_loop();
    void command_loop();
    void follow_hand(const Measurement& m);
    int64_t t_ms() const { return static_cast<int64_t>((now_s() - t0_) * 1000); }

    Config c_;
    VisionCore& core_;
    Outputs out_;
    Watcher watcher_;
    UdpSocket socket_;
    std::unique_ptr<UdpSocket> commands_;
    HandFollower follower_;
    bool following_mode_ = false;
    uint32_t session_, seq_ = 0, request_ = 0;
    double t0_;
    std::map<std::pair<int64_t, int64_t>, std::string> acks_;

    LatestSlot slot_;
    std::mutex queue_lock_;
    std::condition_variable queue_changed_;
    std::deque<std::pair<Measurement, Frame>> queue_;
    bool queue_closed_ = false;

    std::atomic<bool> stop_{false}, finished_{false};
    std::atomic<int> frames_{0}, serial_dropped_{0};
    std::atomic<double> last_fps_{0};
    std::vector<std::thread> threads_;
    std::unique_ptr<Grabber> grabber_;
};

}  // namespace m2
