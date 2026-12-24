// The live picture of the demo programs: the last seconds of commands and measurements. The link thread adds
// samples, the main thread draws them in a window (raylib) or saves them as an SVG file.
#pragma once

#include <atomic>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "link.hpp"
#include "plot.hpp"

namespace m1 {

class LiveView {
public:
    explicit LiveView(double seconds) : seconds_(seconds) {}

    void sample(const Command& command, const FanState& s);
    void mark(const std::string& text);  // a vertical line with a text at the present time
    void set_title(const std::string& title);
    void set_limit(int power_pm);
    FanState last() const;

    double seconds() const { return seconds_; }
    std::string title() const;          // with the present state
    std::vector<Panel> panels() const;  // speed above power
    std::pair<double, double> time_range() const;

private:
    struct Point {
        double t, wanted, rpm, bottom, top, limit;
    };
    mutable std::mutex mutex_;
    const double seconds_;
    std::deque<Point> points_;
    std::deque<std::pair<double, std::string>> marks_;
    std::string title_;
    FanState last_;
    int limit_pm_ = POWER_MAX_PM;
};

bool window_built();  // false: this build has no window (raylib was left out)

// Shows the view until `done` is set or the window is closed. Main thread only (macOS allows no other).
// Returns false when no window can be opened.
bool show_window(const LiveView& view, const std::string& name, const std::atomic<bool>& done);

}  // namespace m1
