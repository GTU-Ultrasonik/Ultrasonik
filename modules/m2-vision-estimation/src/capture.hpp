// Where frames come from, and the newest-frame-only capture.
//
// Cameras and drivers may queue several old frames. The grabber thread therefore reads all the time
// and keeps only the newest frame in a one-place slot; the detection thread always takes the newest
// one, and frames it never took are counted as skipped.
#pragma once
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <opencv2/videoio.hpp>
#include <thread>

#include "config.hpp"
#include "synth.hpp"

namespace m2 {

struct Frame {
    cv::Mat image;
    uint32_t frame_no = 0;
    double t_s = 0;                        // capture time, monotonic clock of the source
    double truth_mm = NaN, seen_mm = NaN;  // synthetic sources only
    double hand_mm = NaN;                  // synthetic sources only
    double arrived_s = 0;                  // when the grabber handed it over (now_s)
};

class Source {
public:
    virtual ~Source() = default;
    virtual std::optional<Frame> read() = 0;  // waits for the next frame; nothing at the end
};

class CameraSource : public Source {
public:
    // Camera index -1 in the settings: the PS3 Eye if there is one, else camera 0. Profile "auto":
    // the PS3 Eye's own profile for a PS3 Eye, else the one of the operating system.
    explicit CameraSource(const Config& config);
    std::optional<Frame> read() override;
    std::string summary() const { return summary_; }  // the format and settings really in force

private:
    cv::VideoCapture cap_;
    uint32_t n_ = 0;
    double t0_ = 0;
    std::string summary_;
};

class VideoSource : public Source {
public:
    VideoSource(const fs::path& file, bool realtime, bool loop);
    std::optional<Frame> read() override;

private:
    cv::VideoCapture cap_;
    bool realtime_, loop_;
    double fps_, t0_;
    uint32_t n_ = 0;
};

class SyntheticSource : public Source {
public:
    SyntheticSource(Scenario scenario, bool realtime = true, bool loop = false);
    std::optional<Frame> read() override;
    std::shared_ptr<std::atomic<double>> ball_target() const { return synth_.target; }

private:
    Synth synth_;
    bool realtime_, loop_;
    double t0_;
};

class LatestSlot {
public:
    void put(Frame frame);
    std::optional<Frame> take(double timeout_s);  // a frame newer than the last one taken
    uint32_t newest() const;
    void close();
    bool closed() const;
    uint32_t skipped() const;

private:
    mutable std::mutex lock_;
    std::condition_variable changed_;
    std::optional<Frame> frame_;
    uint32_t newest_ = 0, skipped_ = 0;
    bool closed_ = false;
};

class Grabber {
public:
    Grabber(Source& source, LatestSlot& slot);
    ~Grabber() { stop(); }
    void stop();

private:
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

}  // namespace m2
