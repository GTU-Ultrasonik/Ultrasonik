#include "panel.hpp"

#include <cmath>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "external/stb_truetype.h"  // comes with raylib

#include "colours.hpp"

namespace m4::panel {

namespace {

constexpr float SIDE = 44;  // free space at the left and right border

Color colour(unsigned rgb, int alpha = 255) {
    return {static_cast<unsigned char>(rgb >> 16), static_cast<unsigned char>(rgb >> 8),
            static_cast<unsigned char>(rgb), static_cast<unsigned char>(alpha)};
}
const Color CHALK = colour(m4::CHALK), GREY = colour(m4::GREY),
            ORANGE_BALL = colour(m4::ORANGE_BALL), SKY = colour(m4::SKY), ALARM = colour(m4::ALARM);

// --- Text ----------------------------------------------------------------------------------------

float scale = 1;

// A typeface. raylib draws its letters; where each letter stands is worked out
// here, because raylib rounds the spaces to whole pixels and ignores the pairs that belong closer
// together, such as "Wa" and "Ta".
struct Typeface {
    std::string file;
    stbtt_fontinfo shapes{};
    float ascent = 0, height = 0;  // of a text of size 1
    std::map<int, Font> sizes;     // the letters as pictures, by size in pixels

    explicit Typeface(const char* name) : file(read_file(MODULE_DIR / "twin/fonts" / name)) {
        stbtt_InitFont(&shapes, data(), 0);
        int up, down, gap;
        stbtt_GetFontVMetrics(&shapes, &up, &down, &gap);
        ascent = up * unit();
        height = (up - down) * unit();
    }
    const unsigned char* data() const {
        return reinterpret_cast<const unsigned char*>(file.data());
    }
    float unit() const { return stbtt_ScaleForMappingEmToPixels(&shapes, 1); }
    const Font& pictures(int size) {
        // Twice as large as on the screen: the letters may stand between two pixels.
        const int pixels = int(std::lround(size * height * scale * 2));
        auto [place, is_new] = sizes.try_emplace(pixels);
        if (is_new) {
            std::vector<int> letters;  // also the Turkish ones, for file names
            for (int letter = 0x20; letter < 0x180; ++letter)
                letters.push_back(letter);
            place->second = LoadFontFromMemory(".otf", data(), int(file.size()), pixels,
                                               letters.data(), int(letters.size()));
            SetTextureFilter(place->second.texture, TEXTURE_FILTER_BILINEAR);
        }
        return place->second;
    }
    // Calls each(letter, x) for every letter and returns the width, all for size 1.
    template <class Each>
    float set(const std::string& text, Each each) {
        auto is_digit = [](int letter) {
            return letter >= '0' && letter <= '9';
        };
        float x = 0;
        int before = 0;
        for (int i = 0, length = 0; i < int(text.size()); i += length) {
            const int letter = GetCodepointNext(text.c_str() + i, &length);
            // Digits keep their places: otherwise a changing number would tremble.
            if (before && !(is_digit(before) && is_digit(letter)))
                x += stbtt_GetCodepointKernAdvance(&shapes, before, letter) * unit();
            each(letter, x);
            int width, left;
            stbtt_GetCodepointHMetrics(&shapes, letter, &width, &left);
            x += width * unit();
            before = letter;
        }
        return x;
    }
};

// Helvetica, as TeX Gyre Heros: bold for the large texts, regular for all others.
Typeface& typeface(int size) {
    static Typeface regular("texgyreheros-regular.otf"), bold("texgyreheros-bold.otf");
    return size > 30 ? bold : regular;
}

float text_width(const std::string& text, int size) {
    return size * typeface(size).set(text, [](int, float) {});
}

// Writes on the base line y and returns where the text ends; `align` is the share of the text that
// lies left of x. A size is the height of the letters' square, as in a text program.
float write(const std::string& text, float x, float y, int size, Color c, float align = 0) {
    const float width = text_width(text, size);
    x -= align * width;
    Typeface& face = typeface(size);
    const Font& pictures = face.pictures(size);
    const float top = std::round((y - size * face.ascent) * scale) / scale;
    face.set(text, [&](int letter, float at) {
        DrawTextCodepoint(pictures, letter, {x + at * size, top}, size * face.height, c);
    });
    return x + width;
}

// A word that can be pressed; it ends at x.
bool word_button(const Layout& l, const std::string& text, float x, float y) {
    const float width = text_width(text, 15);
    const bool over = CheckCollisionPointRec(l.mouse, {x - width - 8, y - 22, width + 16, 32});
    write(text, x, y, 15, over ? CHALK : GREY, 1);
    return over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
}

std::string centimetres(double mm) {
    return format("%.1f", mm / 10);
}

}  // namespace

// --- Layout --------------------------------------------------------------------------------------

Layout layout() {
    Layout l{};
    scale = l.scale = std::max(1.0f, GetWindowScaleDPI().x);
    l.width = GetScreenWidth() / scale;
    l.height = GetScreenHeight() / scale;
    l.time = {SIDE + 124, l.height - 88, l.width - 2 * SIDE - 124, 46};
    l.mouse = {GetMouseX() / scale, GetMouseY() / scale};
    return l;
}

void begin(const Layout& l) {
    Camera2D camera{};
    camera.zoom = l.scale;
    BeginMode2D(camera);
    // Darker below, so that the line of time is readable on everything.
    const int width = int(l.width) + 1, height = int(l.height) + 1, low = int(l.time.y) - 46;
    DrawRectangleGradientV(0, low - 130, width, 130, colour(0x0b0b0b, 0), colour(0x0b0b0b, 205));
    DrawRectangleGradientV(0, low, width, height - low, colour(0x0b0b0b, 205), colour(0x0b0b0b));
}

void end() {
    EndMode2D();
}

// --- Numbers -------------------------------------------------------------------------------------

void draw_scale(const Layout& l, const Camera3D& camera, const Sheet& sheet) {
    const float beside = float(sheet.at("tube.outer_diameter")) / 2 + 5;
    for (int mm = 100; mm < sheet.at("tube.length"); mm += 100) {
        const Vector2 at =
            GetWorldToScreenEx({beside, float(mm), 0}, camera, int(l.width), int(l.height));
        if (camera.position.z > 0 && at.y < l.time.y - 60)
            write(std::to_string(mm / 10), at.x, at.y + 4, 12, Fade(CHALK, 0.55f));
    }
}

void draw_values(const Layout& l, const View& view, const std::string& source) {
    write(source, l.width - SIDE, 52, 14, GREY, 1);
    if (!view.banner().empty())
        write(view.banner(), SIDE, 52, 18, view.fault() ? ALARM : ORANGE_BALL);
    else
        write(view.title(), SIDE, 52, 18, CHALK);

    if (view.ball)
        write(centimetres(*view.ball) + " cm", SIDE - 2, 114, 52, CHALK);
    float y = 156;
    auto row = [&](const std::string& name, const std::string& value, const std::string& more,
                   const Color* line) {
        if (line)
            DrawRectangleRec({SIDE, y - 6, 18, 2}, *line);
        write(name, SIDE + 28, y, 16, CHALK);
        const float after = write(value, SIDE + 146, y, 16, CHALK);
        write(more, after + 10, y, 16, CHALK);
        y += 25;
    };
    if (view.status && view.status->target)
        row("Target", centimetres(*view.status->target) + " cm", "", &ORANGE_BALL);
    if (view.ghost) {
        const long gap = view.ball ? std::lround(*view.ghost - *view.ball) : 0;
        row("Model", centimetres(*view.ghost) + " cm",
            gap ? format("%ld mm %s", std::labs(gap), gap > 0 ? "above" : "below") : std::string(),
            &SKY);
    }
    if (!view.status)
        return;
    row("Bottom blower", format("%.0f rpm", view.status->bottom_rpm), "", nullptr);
    row("Top blower", format("%.0f %%", view.status->top_power / 10), "", nullptr);
    if (!view.game())
        return;
    write(format("%lld points", view.status->game_score.value_or(0)), SIDE - 1, y + 42, 34, CHALK);
    write(view.task(), SIDE, y + 68, 18, CHALK);
}

void draw_hint(const Layout& l, const std::string& text, const std::string& more) {
    write(text, SIDE, l.height / 2, 34, CHALK);
    write(more, SIDE, l.height / 2 + 32, 17, GREY);
}

// --- Time ----------------------------------------------------------------------------------------

void draw_clock(const Layout& l, const std::string& text, const std::string& more) {
    write(text, SIDE + 32, l.time.y + 25, 15, CHALK);
    write(more, SIDE + 32, l.time.y + 44, 13, GREY);
}

bool play_button(const Layout& l, bool playing) {
    const Vector2 c{SIDE + 8, l.time.y + 20};
    const bool over = CheckCollisionPointCircle(l.mouse, c, 20);
    const Color tone = over ? ORANGE_BALL : CHALK;
    if (playing) {
        DrawRectangleRec({c.x - 7, c.y - 9, 5, 18}, tone);
        DrawRectangleRec({c.x + 3, c.y - 9, 5, 18}, tone);
    } else {
        DrawTriangle({c.x - 7, c.y - 10}, {c.x - 7, c.y + 10}, {c.x + 10, c.y}, tone);
    }
    return over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
}

bool speed_button(const Layout& l, double speed) {
    return word_button(l, format("%gx", speed), l.width - SIDE - 104, l.time.y - 22);
}

bool view_button(const Layout& l, bool close_up) {
    return word_button(l, close_up ? "Whole rig" : "Close-up", l.width - SIDE, l.time.y - 22);
}

namespace {

std::string outcome(const CommandLine& c) {
    const std::string at = format(" at %.1f s", c.at_s);
    switch (c.state) {
        case CommandLine::UPCOMING:
            return "comes" + at;
        case CommandLine::SENT:
            return "sent" + at + ", no answer yet";
        case CommandLine::ACCEPTED:
            return "applied" + at;
        default:
            return "refused" + at + ": " + c.reason;
    }
}

// What became of a command, and of those sent together with it.
void draw_outcome(const View& view, const CommandLine& told, float x, float right, float y) {
    for (const CommandLine& c : view.commands) {
        const bool both_past =
            (c.state == CommandLine::UPCOMING) == (told.state == CommandLine::UPCOMING);
        if (!both_past || std::fabs(c.at_s - told.at_s) > 0.5)
            continue;
        const Color tone = c.state == CommandLine::REFUSED ? ALARM : GREY;
        const float start = x + text_width(c.text, 15) + 9;
        // A long reason takes more lines, upwards.
        std::vector<std::string> lines(1);
        std::istringstream words(outcome(c));
        for (std::string word; words >> word;) {
            const std::string longer = lines.back().empty() ? word : lines.back() + " " + word;
            if (start + text_width(longer, 15) > right && !lines.back().empty())
                lines.push_back(word);
            else
                lines.back() = longer;
        }
        y -= 21 * float(lines.size() - 1);
        write(c.text, x, y, 15, CHALK);
        float after = start;
        for (size_t i = 0; i < lines.size(); ++i)
            after = write(lines[i], start, y + 21 * float(i), 15, tone);
        if (lines.size() > 1)
            return;
        x = after + 26;
    }
}

}  // namespace

std::optional<double> draw_time(const Layout& l, const RigData& data, const View& view, double from,
                                double to, double now) {
    const Rectangle& t = l.time;
    auto x = [&](double ms) {
        return t.x + float((ms - from) / (to - from)) * t.width;
    };
    auto y = [&](double mm) {
        return t.y + t.height * float(1 - std::clamp(mm / 1000, 0.0, 1.0));
    };
    if (to <= from)
        return {};

    // What has been flown is bright, what is still to come is faint.
    constexpr float STEP = 2;
    std::optional<double> before = data.heights_at(from).ball;
    for (float at = t.x + STEP; at <= t.x + t.width; at += STEP) {
        const double ms = from + (at - t.x) / t.width * (to - from);
        const std::optional<double> here = data.heights_at(ms).ball;
        if (before && here)
            DrawLineEx({at - STEP, y(*before)}, {at, y(*here)}, 1.5f,
                       Fade(CHALK, ms <= now ? 0.95f : 0.32f));
        before = here;
    }
    const float now_x = x(std::clamp(now, from, to));
    DrawCircleV({now_x, y(view.ball.value_or(0))}, 6, CHALK);

    // The commands: a tick each. The latest is told, or the one under the mouse.
    const CommandLine *told = nullptr, *pointed = nullptr;
    for (const CommandLine& c : view.commands) {
        const float at = std::round(x(data.first + c.at_s * 1000));
        if (at < t.x)
            continue;
        const bool is_refused = c.state == CommandLine::REFUSED;
        const bool is_past = c.state != CommandLine::UPCOMING;
        DrawRectangleRec({at - 1, t.y + t.height + 10, 2, is_refused ? 14.0f : 10.0f},
                         is_refused ? ALARM : Fade(CHALK, is_past ? 0.9f : 0.35f));
        if (is_past)
            told = &c;
        if (CheckCollisionPointRec(l.mouse, {at - 6, t.y, 12, t.height + 26}))
            pointed = &c;
    }
    if (pointed)
        told = pointed;
    if (told)
        draw_outcome(view, *told, t.x, l.width - SIDE - 170, t.y - 22);

    static bool dragging = false;
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
        dragging =
            CheckCollisionPointRec(l.mouse, {t.x - 10, t.y - 8, t.width + 20, t.height + 40});
    if (!dragging || !IsMouseButtonDown(MOUSE_BUTTON_LEFT))
        return {};
    return from + std::clamp((l.mouse.x - t.x) / t.width, 0.0f, 0.9999f) * (to - from);
}

}  // namespace m4::panel
