#include "delay.hpp"

#include <algorithm>
#include <opencv2/imgproc.hpp>

namespace m2 {

LedBoard::LedBoard(const std::string& port) : serial_(port, 115200) {
    // Opening the port may restart the board, and its start messages come first.
    for (const double end = now_s() + 5; now_s() < end;)
        if (!ask('?', 'r', 0.3).empty()) {
            while (!serial_.read(0.05).empty()) {
            }
            set(false);
            slowest_ = 0;
            return;
        }
    throw Error("the board on " + port + " does not answer: is firmware/led_delay on it?");
}

std::string LedBoard::ask(char c, char wanted, double timeout_s) {
    serial_.write(std::string(1, c), 0.1);
    std::string got;
    for (const double end = now_s() + timeout_s; now_s() < end;) {
        got += serial_.read(0.02);
        if (got.find(wanted) != std::string::npos)
            return got;
    }
    return "";
}

double LedBoard::set(bool on) {
    const char c = on ? '1' : '0';
    const double sent = now_s();
    if (ask(c, c, 0.3).empty())
        throw Error("the LED board stopped answering");
    const double answered = now_s();
    slowest_ = std::max(slowest_, answered - sent);
    return (sent + answered) / 2;
}

namespace {

class Watcher {
public:
    Watcher(Source& camera, const std::function<double(bool)>& set_led)
        : set_led_(set_led), grabber_(camera, slot_) {}

    Frame next() {
        std::optional<Frame> f = slot_.take(1);
        if (!f)
            throw Error("the camera sends no pictures");
        return std::move(*f);
    }

    // Looks for the place that gets brighter and darker with the LED.
    void find(DelayResult& result) {
        cv::Mat sums[2];
        std::vector<double> times;
        for (int i = 0; i < 6; ++i) {
            set_led_(i % 2 == 0);
            for (int k = 0; k < 18; ++k) {
                const Frame f = next();
                times.push_back(f.arrived_s);
                if (k < 12)  // the LED may not be seen yet
                    continue;
                cv::Mat grey;
                cv::cvtColor(f.image, grey, cv::COLOR_BGR2GRAY);
                cv::Mat& sum = sums[i % 2];
                if (sum.empty())
                    sum = cv::Mat::zeros(grey.size(), CV_32F);
                cv::accumulate(grey, sum);
            }
        }
        cv::Mat difference = (sums[0] - sums[1]) / 18;
        cv::blur(difference, difference, {5, 5});
        double highest = 0;
        cv::minMaxLoc(difference, nullptr, &highest, nullptr, &result.led);
        result.contrast = highest;
        if (highest < 25)
            throw Error("no blinking LED in the picture: move it closer, or make the room darker");
        spot_ =
            cv::Rect(result.led.x - 2, result.led.y - 2, 5, 5) & cv::Rect({}, difference.size());
        off_ = cv::mean(sums[1](spot_) / 18)[0];
        on_ = cv::mean(sums[0](spot_) / 18)[0];
        std::vector<double> steps;
        for (size_t i = 1; i < times.size(); ++i)
            steps.push_back(times[i] - times[i - 1]);
        period_ = median(steps);
        result.period_ms = period_ * 1000;
    }

    // Switches the LED at `phase` (0..1) of a period after a picture. Returns how long after that
    // the first picture past half brightness came, s; NaN when none did.
    double latency(bool on, double phase) {
        for (int i = 0; i < 6; ++i)
            next();
        sleep_until(next().arrived_s + phase * period_);
        const double switched = set_led_(on);
        while (true) {
            const Frame f = next();
            cv::Mat grey;
            cv::cvtColor(f.image(spot_), grey, cv::COLOR_BGR2GRAY);
            const bool bright = cv::mean(grey)[0] > (on_ + off_) / 2;
            if (f.arrived_s > switched && bright == on)
                return f.arrived_s - switched;
            if (f.arrived_s - switched > 0.3)
                return NaN;
        }
    }

    double period() const { return period_; }

private:
    const std::function<double(bool)>& set_led_;
    LatestSlot slot_;
    Grabber grabber_;
    cv::Rect spot_;
    double on_ = 0, off_ = 0, period_ = 0;
};

}  // namespace

DelayResult measure_delay(Source& camera, const std::function<double(bool)>& set_led,
                          int repetitions, int phases,
                          const std::function<void(int, double)>& progress) {
    DelayResult result;
    Watcher watcher(camera, set_led);
    watcher.find(result);
    set_led(false);
    for (int r = 0; r < repetitions; ++r) {
        double sum[2] = {0, 0};
        int seen[2] = {0, 0};
        for (int i = 0; i < phases; ++i)
            for (bool on : {true, false}) {
                const double s = watcher.latency(on, (i + 0.5) / phases);
                if (std::isfinite(s)) {
                    sum[on] += s;
                    ++seen[on];
                } else {
                    ++result.missed;
                }
            }
        if (!seen[0] || !seen[1])
            throw Error("the camera lost the LED; nothing may move during the test");
        const double mean = (sum[0] / seen[0] + sum[1] / seen[1]) / 2;
        result.delays_ms.push_back((mean - watcher.period() / 2) * 1000);
        if (progress)
            progress(r + 1, result.delays_ms.back());
    }
    result.mean_ms = 0;
    for (double d : result.delays_ms)
        result.mean_ms += d / static_cast<double>(result.delays_ms.size());
    result.largest_deviation_ms = 0;
    for (double d : result.delays_ms)
        result.largest_deviation_ms =
            std::max(result.largest_deviation_ms, std::fabs(d - result.mean_ms));
    return result;
}

}  // namespace m2
