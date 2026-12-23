#include "live.hpp"

#include <algorithm>

namespace m1 {

void LiveView::sample(const Command& command, const FanState& s) {
    std::lock_guard<std::mutex> lock(mutex_);
    double wanted = 0;
    if (s.state == M1_RUN) {
        if (command.config)  // a settings frame: the speed command is still the last one
            wanted = points_.empty() ? 0 : points_.back().wanted;
        else if ((command.flags & CT_FCMD_ENABLE) && !(command.flags & CT_FCMD_BENCH))
            wanted = std::min(command.rpm, RPM_MAX);
    }
    points_.push_back({s.t_s, wanted, static_cast<double>(s.rpm), s.bottom_pm / 10.0, s.top_pm / 10.0,
                       limit_pm_ / 10.0});
    while (points_.back().t - points_.front().t > seconds_)
        points_.pop_front();
    while (!marks_.empty() && marks_.front().first < points_.front().t)
        marks_.pop_front();
    last_ = s;
}

void LiveView::mark(const std::string& text) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!points_.empty())
        marks_.push_back({points_.back().t, text});
}

void LiveView::set_title(const std::string& title) {
    std::lock_guard<std::mutex> lock(mutex_);
    title_ = title;
}

void LiveView::set_limit(int power_pm) {
    std::lock_guard<std::mutex> lock(mutex_);
    limit_pm_ = power_pm;
}

FanState LiveView::last() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_;
}

std::string LiveView::title() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string out = title_.empty() ? "" : title_ + "   ";
    if (points_.empty())
        return out + "waiting for the board";
    out += std::string("state: ") + state_name(last_.state);
    if (last_.fault != M1F_NONE)
        out += std::string(" (") + fault_name(last_.fault) + ")";
    return out;
}

std::pair<double, double> LiveView::time_range() const {
    std::lock_guard<std::mutex> lock(mutex_);
    const double from = points_.empty() ? 0 : points_.front().t;
    return {from, std::max(from + seconds_, points_.empty() ? 0 : points_.back().t)};
}

std::vector<Panel> LiveView::panels() const {
    std::lock_guard<std::mutex> lock(mutex_);
    Panel speed{"", "", "speed, rpm"}, power{"", "s", "power, %"};
    speed.y_min = power.y_min = 0;
    speed.y_max = RPM_MAX * 1.1;
    power.y_max = 105;
    speed.weight = 3;
    power.weight = 2;
    speed.marks.assign(marks_.begin(), marks_.end());
    for (const auto& m : marks_)
        power.marks.push_back({m.first, ""});
    Curve wanted, rpm, bottom, top, limit;
    for (const Point& p : points_) {
        for (Curve* c : {&wanted, &rpm, &bottom, &top, &limit})
            c->x.push_back(p.t);
        wanted.y.push_back(p.wanted);
        rpm.y.push_back(p.rpm);
        bottom.y.push_back(p.bottom);
        top.y.push_back(p.top);
        limit.y.push_back(p.limit);
    }
    wanted.color = "#777777", wanted.label = "commanded", wanted.dashed = true;
    rpm.color = "#1f77b4", rpm.label = "measured";
    bottom.color = "#ff7f0e", bottom.label = "bottom blower";
    top.color = "#2ca02c", top.label = "top blower";
    limit.color = "#d62728", limit.label = "limit", limit.dashed = true;
    speed.curves = {wanted, rpm};
    power.curves = {limit, bottom, top};
    return {speed, power};
}

}  // namespace m1
