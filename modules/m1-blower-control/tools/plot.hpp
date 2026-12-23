// Line plots as SVG files (open them in a browser; GitHub shows them in a report).
#pragma once

#include <filesystem>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace m1 {

struct Curve {
    std::vector<double> x, y;  // a NaN in y breaks the line
    std::string color;
    std::string label;  // empty: not in the legend
    bool dashed = false, dots = false, steps = false;
};

struct Panel {
    std::string title, x_label, y_label;
    std::vector<Curve> curves = {};
    std::vector<std::pair<double, std::string>> marks = {};    // vertical lines with a text
    std::vector<std::pair<double, std::string>> y_names = {};  // names instead of numbers on the y axis
    double y_min = std::numeric_limits<double>::quiet_NaN(), y_max = y_min;  // NaN: from the data
    double weight = 1;                                                       // height against the other panels
};

// Round tick positions inside lo..hi, about `count` of them.
std::vector<double> ticks(double lo, double hi, int count);
std::string number(double value);  // shortest text, for tick labels

// Panels below each other, or side by side in one row. Throws std::runtime_error when the file cannot be written.
void write_svg(const std::filesystem::path& path, const std::string& title, const std::vector<Panel>& panels,
               int width, int height, bool side_by_side = false);

}  // namespace m1
