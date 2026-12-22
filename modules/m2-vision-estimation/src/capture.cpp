#include "capture.hpp"

#include <map>

#include "platform.hpp"

namespace m2 {

// --- Camera --------------------------------------------------------------------------------------

namespace {

const std::map<std::string, int> BACKENDS = {{"MSMF", cv::CAP_MSMF},
                                             {"DSHOW", cv::CAP_DSHOW},
                                             {"V4L2", cv::CAP_V4L2},
                                             {"AVFOUNDATION", cv::CAP_AVFOUNDATION},
                                             {"ANY", cv::CAP_ANY}};
const std::map<std::string, int> PROPERTIES = {
    {"buffer_size", cv::CAP_PROP_BUFFERSIZE},     {"auto_exposure", cv::CAP_PROP_AUTO_EXPOSURE},
    {"exposure", cv::CAP_PROP_EXPOSURE},          {"gain", cv::CAP_PROP_GAIN},
    {"auto_white_balance", cv::CAP_PROP_AUTO_WB}, {"white_balance", cv::CAP_PROP_WB_TEMPERATURE},
    {"autofocus", cv::CAP_PROP_AUTOFOCUS},        {"focus", cv::CAP_PROP_FOCUS}};
constexpr int SETTLE_FRAMES = 15;  // the first pictures still have the old exposure

std::string fourcc_text(double code) {
    const int c = static_cast<int>(code);
    std::string out;
    for (int i = 0; i < 4; ++i) {
        const char letter = static_cast<char>((c >> (8 * i)) & 255);
        out += letter >= 32 && letter < 127 ? letter : '?';
    }
    return out;
}

}  // namespace

CameraSource::CameraSource(const Config& config) {
    auto cam = config.camera;
    const char* const PS3_EYE = "ov534";  // the name of its Linux driver
    if (cam.index < 0)
        cam.index = std::max(find_camera(PS3_EYE), 0);
    const bool automatic = cam.profile.empty() || cam.profile == "auto";
    const CameraProfile profile = load_camera_profile(
        automatic && camera_driver(cam.index) == PS3_EYE ? "ps3eye" : cam.profile);

    std::string backend;
    for (const std::string& name : profile.backends) {
        const auto known = BACKENDS.find(name);
        if (known != BACKENDS.end() && cap_.open(cam.index, known->second)) {
            backend = name;
            break;
        }
    }
    if (!cap_.isOpened())
        throw Error(format(
            "camera %d could not be opened (profile '%s'); is it plugged in, and does another "
            "program use it?",
            cam.index, profile.name.c_str()));
    if (profile.fourcc.size() == 4)
        cap_.set(cv::CAP_PROP_FOURCC,
                 cv::VideoWriter::fourcc(profile.fourcc[0], profile.fourcc[1], profile.fourcc[2],
                                         profile.fourcc[3]));
    cap_.set(cv::CAP_PROP_FRAME_WIDTH, cam.width);
    cap_.set(cv::CAP_PROP_FRAME_HEIGHT, cam.height);
    cap_.set(cv::CAP_PROP_FPS, cam.fps);

    std::string settings;
    for (const auto& [key, value] : profile.settings) {
        if (key == "auto_gain") {  // OpenCV has no name for it
            const bool ok = set_camera_auto_gain(cam.index, value != 0);
            settings += format("  auto_gain: wanted %g, %s\n", value, ok ? "set" : "NOT SET");
            continue;
        }
        const int property = PROPERTIES.at(key);
        const bool ok = cap_.set(property, value);
        settings += format("  %s: wanted %g, %s, reads back %g\n", key.c_str(), value,
                           ok ? "set" : "NOT SET", cap_.get(property));
    }
    summary_ =
        format("camera %d through %s, profile '%s': %g x %g, %s, %g fps\n", cam.index,
               backend.c_str(), profile.name.c_str(), cap_.get(cv::CAP_PROP_FRAME_WIDTH),
               cap_.get(cv::CAP_PROP_FRAME_HEIGHT),
               fourcc_text(cap_.get(cv::CAP_PROP_FOURCC)).c_str(), cap_.get(cv::CAP_PROP_FPS)) +
        settings;
    cv::Mat unused;
    for (int i = 0; i < SETTLE_FRAMES; ++i)
        if (!cap_.read(unused))
            throw Error("the camera opened but sends no pictures");
    t0_ = now_s();
}

std::optional<Frame> CameraSource::read() {
    Frame f;
    if (!cap_.read(f.image) || f.image.empty())
        return std::nullopt;
    f.t_s = now_s() - t0_;
    f.frame_no = ++n_;
    f.image = f.image.clone();  // the next read must not change this picture
    return f;
}

// --- Video file ----------------------------------------------------------------------------------

VideoSource::VideoSource(const fs::path& file, bool realtime, bool loop)
    : cap_(file.string()), realtime_(realtime), loop_(loop), t0_(now_s()) {
    if (!cap_.isOpened())
        throw Error("cannot open video " + file.string());
    fps_ = cap_.get(cv::CAP_PROP_FPS);
    if (!(fps_ > 0))
        fps_ = 60;
}

std::optional<Frame> VideoSource::read() {
    cv::Mat image;
    if (!cap_.read(image) && loop_) {
        cap_.set(cv::CAP_PROP_POS_FRAMES, 0);
        cap_.read(image);
    }
    if (image.empty())
        return std::nullopt;
    Frame f;
    f.image = image.clone();
    f.t_s = n_ / fps_;
    f.frame_no = ++n_;
    if (realtime_)
        sleep_until(t0_ + f.t_s);
    return f;
}

// --- Synthetic -----------------------------------------------------------------------------------

SyntheticSource::SyntheticSource(Scenario scenario, bool realtime, bool loop)
    : synth_(std::move(scenario)), realtime_(realtime), loop_(loop), t0_(now_s()) {}

std::optional<Frame> SyntheticSource::read() {
    SynthFrame s = synth_.next();
    if (s.frame_no >= synth_.frames() && !loop_)
        return std::nullopt;
    if (realtime_)
        sleep_until(t0_ + s.t_s);
    Frame f;
    f.image = std::move(s.image);
    f.frame_no = static_cast<uint32_t>(s.frame_no) + 1;
    f.t_s = s.t_s;
    f.truth_mm = s.truth_mm;
    f.seen_mm = s.seen_mm;
    f.hand_mm = s.hand_mm;
    return f;
}

// --- Newest frame only ---------------------------------------------------------------------------

void LatestSlot::put(Frame frame) {
    frame.arrived_s = now_s();
    std::lock_guard<std::mutex> guard(lock_);
    if (frame_)
        ++skipped_;
    newest_ = frame.frame_no;
    frame_ = std::move(frame);
    changed_.notify_all();
}

std::optional<Frame> LatestSlot::take(double timeout_s) {
    std::unique_lock<std::mutex> guard(lock_);
    changed_.wait_for(guard, std::chrono::duration<double>(timeout_s),
                      [this] { return frame_ || closed_; });
    std::optional<Frame> out;
    out.swap(frame_);
    return out;
}

uint32_t LatestSlot::newest() const {
    std::lock_guard<std::mutex> guard(lock_);
    return newest_;
}

uint32_t LatestSlot::skipped() const {
    std::lock_guard<std::mutex> guard(lock_);
    return skipped_;
}

bool LatestSlot::closed() const {
    std::lock_guard<std::mutex> guard(lock_);
    return closed_;
}

void LatestSlot::close() {
    std::lock_guard<std::mutex> guard(lock_);
    closed_ = true;
    changed_.notify_all();
}

Grabber::Grabber(Source& source, LatestSlot& slot)
    : thread_([this, &source, &slot] {
          while (!stop_) {
              std::optional<Frame> f = source.read();
              if (!f)
                  break;
              slot.put(std::move(*f));
          }
          slot.close();
      }) {}

void Grabber::stop() {
    stop_ = true;
    if (thread_.joinable())
        thread_.join();
}

}  // namespace m2
