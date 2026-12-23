// The window of the program: the camera's picture turned upright, what M2 sees in it, and the last
// seconds of the raw, filtered and true height, the hand and its target.
#pragma once
#include <deque>

#include "pipeline.hpp"

namespace m2 {

class View {
public:
    explicit View(const Config& config) : c_(config) {}
    void push(const HeightMsg& msg, const Measurement& m, const Frame& f);  // from any thread
    cv::Mat draw(const VisionCore& core) const;

    // Shows the window until it is closed, `q` is pressed or `done` returns true. Main thread only.
    void run(VisionCore& core, const std::function<bool()>& done);

private:
    struct Sample {
        double t, raw, filtered, truth, hand, target;
        bool bridged;
    };
    Config c_;
    mutable std::mutex lock_;
    std::deque<Sample> samples_;
    HeightMsg msg_;
    Measurement m_;
    cv::Mat image_;
};

// A plain chart: lines and dots over time, used by the window and by the test report.
struct Series {
    std::string name;
    cv::Scalar colour;
    std::vector<double> y;  // NaN = no value
    bool dots = false;
    int width = 1;
};
void draw_chart(cv::Mat& image, const cv::Rect& area, const std::string& title,
                const std::vector<double>& t, const std::vector<Series>& series);

}  // namespace m2
