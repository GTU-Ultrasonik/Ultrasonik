#include "plot.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace m1 {

namespace {

std::string escape(const std::string& text) {
    std::string out;
    for (char c : text) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}

std::string fixed(double value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1f", value);
    return text;
}

struct Box {
    double x, y, w, h;
};

void write_text(std::ostream& out, double x, double y, const std::string& text, const char* more = "") {
    out << "<text x=\"" << fixed(x) << "\" y=\"" << fixed(y) << "\" " << more << ">" << escape(text) << "</text>\n";
}

void draw(std::ostream& out, const Panel& p, const Box& b) {
    double x0 = INFINITY, x1 = -INFINITY, y0 = INFINITY, y1 = -INFINITY;
    for (const Curve& c : p.curves) {
        for (size_t i = 0; i < c.x.size(); ++i) {
            if (!std::isfinite(c.y[i]))
                continue;
            x0 = std::min(x0, c.x[i]), x1 = std::max(x1, c.x[i]);
            y0 = std::min(y0, c.y[i]), y1 = std::max(y1, c.y[i]);
        }
    }
    if (!(x1 >= x0))
        x0 = y0 = 0, x1 = y1 = 1;
    if (x1 == x0)
        x1 = x0 + 1;
    const double margin = y1 > y0 ? 0.05 * (y1 - y0) : 1;
    y0 = std::isfinite(p.y_min) ? p.y_min : y0 - margin;
    y1 = std::isfinite(p.y_max) ? p.y_max : y1 + margin;
    auto px = [&](double x) { return b.x + (x - x0) / (x1 - x0) * b.w; };
    auto py = [&](double y) { return b.y + b.h - (std::clamp(y, y0, y1) - y0) / (y1 - y0) * b.h; };

    out << "<g stroke=\"#dddddd\">\n";
    const auto x_ticks = ticks(x0, x1, std::max(2, static_cast<int>(b.w / 80)));
    std::vector<std::pair<double, std::string>> y_ticks = p.y_names;
    if (y_ticks.empty())
        for (double y : ticks(y0, y1, std::max(2, static_cast<int>(b.h / 40))))
            y_ticks.push_back({y, number(y)});
    for (double x : x_ticks)
        out << "<path d=\"M" << fixed(px(x)) << ' ' << fixed(b.y) << 'v' << fixed(b.h) << "\"/>\n";
    for (const auto& [y, name] : y_ticks)
        out << "<path d=\"M" << fixed(b.x) << ' ' << fixed(py(y)) << 'h' << fixed(b.w) << "\"/>\n";
    out << "</g>\n";
    for (double x : x_ticks)
        write_text(out, px(x), b.y + b.h + 14, number(x), "text-anchor=\"middle\"");
    for (const auto& [y, name] : y_ticks)
        write_text(out, b.x - 5, py(y) + 4, name, "text-anchor=\"end\"");

    for (const auto& [x, text] : p.marks) {
        out << "<path d=\"M" << fixed(px(x)) << ' ' << fixed(b.y) << 'v' << fixed(b.h)
            << "\" stroke=\"#555555\" stroke-dasharray=\"2 3\"/>\n";
        write_text(out, px(x) + 4, b.y + 13, text);
    }
    for (const Curve& c : p.curves) {
        std::ostringstream path, dots;
        bool pen = false;
        double last_y = 0;
        for (size_t i = 0; i < c.x.size(); ++i) {
            if (!std::isfinite(c.y[i])) {
                pen = false;
                continue;
            }
            const std::string x = fixed(px(c.x[i])), y = fixed(py(c.y[i]));
            if (pen && c.steps)
                path << 'L' << x << ' ' << fixed(py(last_y));
            path << (pen ? 'L' : 'M') << x << ' ' << y;
            if (c.dots)
                dots << "<circle cx=\"" << x << "\" cy=\"" << y << "\" r=\"3\" fill=\"" << c.color << "\"/>\n";
            last_y = c.y[i];
            pen = true;
        }
        out << "<path d=\"" << path.str() << "\" fill=\"none\" stroke=\"" << c.color << "\" stroke-width=\"1.5\""
            << (c.dashed ? " stroke-dasharray=\"6 4\"" : "") << "/>\n"
            << dots.str();
    }
    out << "<rect x=\"" << fixed(b.x) << "\" y=\"" << fixed(b.y) << "\" width=\"" << fixed(b.w) << "\" height=\""
        << fixed(b.h) << "\" fill=\"none\" stroke=\"#333333\"/>\n";

    if (!p.title.empty())
        write_text(out, b.x + b.w / 2, b.y - 7, p.title, "text-anchor=\"middle\" font-weight=\"bold\"");
    write_text(out, b.x + b.w / 2, b.y + b.h + 30, p.x_label, "text-anchor=\"middle\"");
    out << "<g transform=\"translate(" << fixed(b.x - 45) << ' ' << fixed(b.y + b.h / 2) << ") rotate(-90)\">";
    write_text(out, 0, 0, p.y_label, "text-anchor=\"middle\"");
    out << "</g>\n";

    double row = b.y + b.h - 8;  // the legend, bottom right: speeds and powers start low on the left
    for (auto c = p.curves.rbegin(); c != p.curves.rend(); ++c) {
        if (c->label.empty())
            continue;
        out << "<path d=\"M" << fixed(b.x + b.w - 30) << ' ' << fixed(row - 4) << "h24\" stroke=\"" << c->color
            << "\" stroke-width=\"2\"" << (c->dashed ? " stroke-dasharray=\"6 4\"" : "") << "/>\n";
        write_text(out, b.x + b.w - 35, row, c->label, "text-anchor=\"end\"");
        row -= 15;
    }
}

}  // namespace

std::vector<double> ticks(double lo, double hi, int count) {
    std::vector<double> out;
    if (!(hi > lo) || count < 1)
        return out;
    const double raw = (hi - lo) / count, power = std::pow(10, std::floor(std::log10(raw)));
    double step = 10 * power;
    for (double nice : {1.0, 2.0, 5.0}) {
        if (nice * power >= raw) {
            step = nice * power;
            break;
        }
    }
    for (double k = std::ceil(lo / step - 1e-9); k * step <= hi + 1e-9 * step; ++k)
        out.push_back(k * step + 0.0);
    return out;
}

std::string number(double value) {
    char text[32];
    std::snprintf(text, sizeof text, "%.6g", value);
    return text;
}

void write_svg(const std::filesystem::path& path, const std::string& title, const std::vector<Panel>& panels,
               int width, int height, bool side_by_side) {
    std::ofstream out(path, std::ios::binary);
    out << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << width << "\" height=\"" << height
        << "\" viewBox=\"0 0 " << width << ' ' << height << "\" font-family=\"sans-serif\" font-size=\"11\">\n"
        << "<rect width=\"100%\" height=\"100%\" fill=\"white\"/>\n";
    if (!title.empty())
        write_text(out, width / 2.0, 18, title, "text-anchor=\"middle\" font-size=\"13\" font-weight=\"bold\"");
    const double left = 62, right = 14, above = 24, below = 38, top = title.empty() ? 0 : 20;
    double total = 0, at = 0;
    for (const Panel& p : panels)
        total += p.weight;
    for (const Panel& p : panels) {
        const double part = p.weight / total;
        Box b;
        if (side_by_side)
            b = {at * width + left, top + above, part * width - left - right, height - top - above - below};
        else
            b = {left, top + at * (height - top) + above, width - left - right,
                 part * (height - top) - above - below};
        draw(out, p, b);
        at += part;
    }
    out << "</svg>\n";
    out.close();
    if (!out)
        throw std::runtime_error("cannot write " + path.string());
}

}  // namespace m1
