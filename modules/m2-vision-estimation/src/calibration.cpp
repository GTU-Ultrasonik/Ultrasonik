#include "calibration.hpp"

#include <algorithm>
#include <opencv2/core.hpp>

namespace m2 {

double Calibration::marks_mm(double col) const {
    double h = 0;
    for (double c : coeffs)
        h = h * col + c;
    return h;
}

double Calibration::to_height(double col) const {
    const double axis = marks_mm(principal_col);
    return axis + (marks_mm(col) - axis) * parallax_factor;
}

double Calibration::to_column(double height_mm) const {
    double u = principal_col;
    for (int i = 0; i < 20; ++i) {
        const double step = (height_mm - to_height(u)) * ball_px_per_mm(u);
        u += step;
        if (std::fabs(step) < 1e-6)
            break;
    }
    return u;
}

double Calibration::ball_px_per_mm(double col) const {
    double slope = 0;  // mm per px at the marks
    const int degree = static_cast<int>(coeffs.size()) - 1;
    for (int i = 0; i < degree; ++i)
        slope = slope * col + coeffs[static_cast<size_t>(i)] * (degree - i);
    return 1 / (std::fabs(slope) * parallax_factor);
}

Calibration Calibration::fit(const std::vector<double>& mark_cols, const Config& config) {
    const auto& g = config.geometry;
    Calibration c;
    c.mark_cols = mark_cols;
    c.mark_heights_mm = g.mark_heights_mm;
    c.principal_col = g.principal_col;
    c.parallax_factor = (g.marks_distance_mm + g.ball_behind_marks_mm) / g.marks_distance_mm;
    std::sort(c.mark_cols.begin(), c.mark_cols.end());
    const int n = static_cast<int>(c.mark_cols.size()), terms = g.calibration_degree + 1;
    if (c.mark_cols.size() != g.mark_heights_mm.size())
        throw Error(
            format("found %d marks, expected %d", n, static_cast<int>(g.mark_heights_mm.size())));
    for (int i = 1; i < n; ++i)
        if (c.mark_cols[static_cast<size_t>(i)] - c.mark_cols[static_cast<size_t>(i - 1)] < 5)
            throw Error("marks too close together");

    // Least squares in u / scale, so that the powers stay of similar size.
    const double scale = 100;
    cv::Mat a(n, terms, CV_64F), b(n, 1, CV_64F), x;
    for (int i = 0; i < n; ++i) {
        for (int k = 0; k < terms; ++k)
            a.at<double>(i, k) =
                std::pow(c.mark_cols[static_cast<size_t>(i)] / scale, terms - 1 - k);
        b.at<double>(i) = g.mark_heights_mm[static_cast<size_t>(i)];
    }
    cv::solve(a, b, x, cv::DECOMP_SVD);
    for (int k = 0; k < terms; ++k)
        c.coeffs.push_back(x.at<double>(k) / std::pow(scale, terms - 1 - k));

    double sum = 0;
    for (int i = 0; i < n; ++i)
        sum += std::pow(c.marks_mm(c.mark_cols[static_cast<size_t>(i)]) - b.at<double>(i), 2);
    c.residual_mm = std::sqrt(sum / n);
    if (c.residual_mm > 3)
        throw Error(format("mark fit residual %.1f mm too large", c.residual_mm));
    return c;
}

Calibration Calibration::rough(const Config& config) {
    Calibration c;
    const double mm_per_px = config.geometry.ball_diameter_mm / 22;
    c.principal_col = config.geometry.principal_col;
    c.coeffs = {mm_per_px, 500 - mm_per_px * c.principal_col};
    return c;
}

double Calibration::moved_px(const std::vector<double>& found_cols) const {
    if (found_cols.size() != mark_cols.size())
        return std::numeric_limits<double>::infinity();
    std::vector<double> found = found_cols;
    std::sort(found.begin(), found.end());
    double worst = 0;
    for (size_t i = 0; i < found.size(); ++i)
        worst = std::max(worst, std::fabs(found[i] - mark_cols[i]));
    return worst;
}

void Calibration::save(const fs::path& file) const {
    auto list = [](const std::vector<double>& values) {
        std::string out = "[";
        for (size_t i = 0; i < values.size(); ++i)
            out += (i ? ", " : "") + format("%.17g", values[i]);
        return out + "]";
    };
    write_file(file,
               format("{\n  \"coeffs\": %s,\n  \"mark_cols\": %s,\n  \"mark_heights_mm\": %s,\n"
                      "  \"principal_col\": %.17g,\n  \"parallax_factor\": %.17g,\n"
                      "  \"residual_mm\": %.17g\n}\n",
                      list(coeffs).c_str(), list(mark_cols).c_str(), list(mark_heights_mm).c_str(),
                      principal_col, parallax_factor, residual_mm));
}

std::optional<Calibration> Calibration::load(const fs::path& file) {
    try {
        const Json all = Json::parse(read_file(file));
        Calibration c;
        c.coeffs = all.numbers("coeffs");
        c.mark_cols = all.numbers("mark_cols");
        c.mark_heights_mm = all.numbers("mark_heights_mm");
        c.principal_col = all.num("principal_col");
        c.parallax_factor = all.num("parallax_factor");
        c.residual_mm = all.num("residual_mm");
        if (c.coeffs.size() < 2 || c.mark_cols.empty())
            return std::nullopt;
        return c;
    } catch (const Error&) {
        return std::nullopt;
    }
}

}  // namespace m2
