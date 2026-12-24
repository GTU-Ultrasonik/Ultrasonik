// The window of the live view, drawn with raylib. Without raylib (M1_WINDOW off) only the console is left.
#include "live.hpp"

#ifndef M1_HAS_WINDOW

namespace m1 {
bool window_built() { return false; }
bool show_window(const LiveView&, const std::string&, const std::atomic<bool>&) { return false; }
}  // namespace m1

#else

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <raylib.h>

namespace m1 {

namespace {

constexpr Color GRID = {225, 225, 225, 255}, FRAME = {60, 60, 60, 255}, INK = {40, 40, 40, 255},
                MARK = {130, 80, 170, 255};

Color color_of(const std::string& html) {  // "#1f77b4"
    const auto rgb = static_cast<unsigned>(std::strtoul(html.c_str() + 1, nullptr, 16));
    return {static_cast<unsigned char>(rgb >> 16), static_cast<unsigned char>(rgb >> 8),
            static_cast<unsigned char>(rgb), 255};
}

void text_right(const std::string& text, float x, float y, int size, Color color) {
    DrawText(text.c_str(), static_cast<int>(x) - MeasureText(text.c_str(), size), static_cast<int>(y), size, color);
}

void draw_panel(const Panel& p, const Rectangle& b, double t0, double t1) {
    auto px = [&](double t) { return b.x + static_cast<float>((t - t0) / (t1 - t0)) * b.width; };
    auto py = [&](double v) {
        const double part = (std::clamp(v, p.y_min, p.y_max) - p.y_min) / (p.y_max - p.y_min);
        return b.y + b.height - static_cast<float>(part) * b.height;
    };
    for (double t : ticks(t0, t1, 10)) {
        DrawLineV({px(t), b.y}, {px(t), b.y + b.height}, GRID);
        const std::string name = number(t);
        DrawText(name.c_str(), static_cast<int>(px(t)) - MeasureText(name.c_str(), 10) / 2,
                 static_cast<int>(b.y + b.height) + 5, 10, INK);
    }
    for (double v : ticks(p.y_min, p.y_max, 6)) {
        DrawLineV({b.x, py(v)}, {b.x + b.width, py(v)}, GRID);
        text_right(number(v), b.x - 6, py(v) - 5, 10, INK);
    }
    for (const auto& [t, text] : p.marks) {
        DrawLineV({px(t), b.y}, {px(t), b.y + b.height}, MARK);
        DrawTextPro(GetFontDefault(), text.c_str(), {px(t) + 14, b.y + 6}, {0, 0}, 90, 10, 1, MARK);
    }
    float legend = b.y + 8;
    for (const Curve& c : p.curves) {
        const Color color = color_of(c.color);
        for (size_t i = 1; i < c.x.size(); ++i) {
            if (c.dashed && (static_cast<long>(c.x[i] * 100) / 8) % 2)
                continue;
            DrawLineEx({px(c.x[i - 1]), py(c.y[i - 1])}, {px(c.x[i]), py(c.y[i])}, c.dashed ? 1.5f : 2.5f, color);
        }
        DrawRectangleRec({b.x + b.width + 14, legend + 2, 18, 4}, color);
        DrawText(c.label.c_str(), static_cast<int>(b.x + b.width) + 38, static_cast<int>(legend) - 1, 10, INK);
        legend += 18;
    }
    DrawRectangleLinesEx(b, 1, FRAME);
    DrawText(p.y_label.c_str(), static_cast<int>(b.x), static_cast<int>(b.y) - 14, 10, INK);
}

}  // namespace

bool window_built() { return true; }

bool show_window(const LiveView& view, const std::string& name, const std::atomic<bool>& done) {
#ifdef __linux__
    const char* display = std::getenv("DISPLAY");
    if (!display || !*display)  // raylib 5.5 crashes without a screen
        return false;
#endif
    SetTraceLogLevel(LOG_NONE);
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT | FLAG_WINDOW_HIGHDPI);
    InitWindow(1150, 640, name.c_str());
    if (!IsWindowReady())
        return false;
    SetWindowMinSize(600, 400);
    SetExitKey(KEY_NULL);  // Escape does not close it, only the window's own button
    SetTargetFPS(30);
    while (!done && !WindowShouldClose()) {
        const auto panels = view.panels();
        const auto [t0, t1] = view.time_range();
        const float w = static_cast<float>(GetScreenWidth()), h = static_cast<float>(GetScreenHeight());
        const float left = 60, right = 140, top = 62, gap = 44, below = 30;
        const float space = h - top - gap - below;
        BeginDrawing();
        ClearBackground(RAYWHITE);
        DrawText(view.title().c_str(), static_cast<int>(left), 14, 20, INK);
        draw_panel(panels[0], {left, top, w - left - right, space * 0.6f}, t0, t1);
        draw_panel(panels[1], {left, top + space * 0.6f + gap, w - left - right, space * 0.4f}, t0, t1);
        EndDrawing();
    }
    CloseWindow();
    return true;
}

}  // namespace m1

#endif
