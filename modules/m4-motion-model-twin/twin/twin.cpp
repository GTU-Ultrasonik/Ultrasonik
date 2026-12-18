// The 3D digital twin: a window that shows the rig, the real ball, the ghost ball and the commands.
// It plays a session file, again after every change of the file, or shows live data from the
// gateway. It only watches: nothing here can send a command.
//
//   m4_twin                        the last flight of `m4 scenario`
//   m4_twin FILE                   a session file (or drop one on the window)
//   m4_twin --live ws://HOST:PORT/PATH
//   m4_twin ... --at SECONDS --rig --shot FILE.png      one picture, then the end
//   m4_twin ... --check SECONDS                         measures the drawing speed (R4.11)
#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>

#include <cstdarg>
#include <iostream>

#include "net.hpp"
#include "rig.hpp"
#include "shading.hpp"

using namespace m4;

namespace {

constexpr int BAR = 48;  // height of the bar at the top

Color colour(unsigned rgb, int alpha = 255) {
    return {static_cast<unsigned char>(rgb >> 16), static_cast<unsigned char>(rgb >> 8),
            static_cast<unsigned char>(rgb), static_cast<unsigned char>(alpha)};
}
const Color WHITE_TEXT = colour(0xeef2f6), GREY_TEXT = colour(0xa9b6c6),
            PANEL = colour(0x0a0f18, 215), EDGE = colour(0x2e3b4e);

// --- Text ----------------------------------------------------------------------------------------

struct Fonts {
    std::map<std::pair<int, bool>, Font> loaded;

    const Font& get(int size, bool bold) {
        auto [place, is_new] = loaded.try_emplace({size, bold}, GetFontDefault());
        if (!is_new)
            return place->second;
        const char* files[][2] = {
            {"C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/segoeuib.ttf"},
            {"/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
             "/usr/share/fonts/truetype/ubuntu/Ubuntu-B.ttf"},
            {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
             "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"},
            {"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
             "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"}};
        for (auto& file : files) {
            if (FileExists(file[bold])) {
                place->second = LoadFontEx(file[bold], size, nullptr, 0);
                break;
            }
        }
        return place->second;
    }
} fonts;

float text_width(const std::string& text, int size, bool bold) {
    return MeasureTextEx(fonts.get(size, bold), text.c_str(), float(size), 0).x;
}

// align: 0 left of x, 0.5 centred on x, 1 ends at x
void write(const std::string& text, float x, float y, int size, Color c, bool bold = false,
           float align = 0) {
    const Vector2 at{std::round(x - align * text_width(text, size, bold)), std::round(y)};
    DrawTextEx(fonts.get(size, bold), text.c_str(), at, float(size), 0, c);
}

// Splits a text into lines that fit the width.
std::vector<std::string> wrap(const std::string& text, int size, float width) {
    std::vector<std::string> lines(1);
    std::istringstream words(text);
    for (std::string word; words >> word;) {
        std::string longer = lines.back().empty() ? word : lines.back() + " " + word;
        if (text_width(longer, size, false) > width && !lines.back().empty())
            lines.push_back(word);
        else
            lines.back() = longer;
    }
    return lines;
}

void panel(Rectangle r, Color fill = PANEL, Color edge = EDGE) {
    DrawRectangleRounded(r, 16 / std::min(r.width, r.height), 6, fill);
    DrawRectangleRoundedLinesEx(r, 16 / std::min(r.width, r.height), 6, 1, edge);
}

bool button(Rectangle r, const std::string& label) {
    const bool over = CheckCollisionPointRec(GetMousePosition(), r);
    panel(r, colour(over ? 0x34404f : 0x26303d), colour(0x45525f));
    write(label, r.x + r.width / 2, r.y + 8, 16, WHITE_TEXT, false, 0.5);
    return over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
}

// --- 3D scene ------------------------------------------------------------------------------------

const char* const VERTEX = R"(#version 330
in vec3 a_place; in vec3 a_normal; in vec4 a_paint; in vec4 a_surface;
uniform mat4 to_screen;
out vec3 place; out vec3 normal; out vec4 paint; out vec4 surface;
void main() {
    place = a_place; normal = a_normal; paint = a_paint; surface = a_surface;
    gl_Position = to_screen * vec4(a_place, 1.0);
})";

// The main lamp's shadows: a point is dark when the shadow map holds something nearer to the lamp.
// Five samples around it make the border soft.
const std::string FRAGMENT = std::string(R"(#version 330
in vec3 place; in vec3 normal; in vec4 paint; in vec4 surface;
uniform vec3 eye; uniform mat4 to_lamp; uniform sampler2D shadows;
out vec4 result;
float lit(vec3 p, vec3 n) {
    vec3 at = (to_lamp * vec4(p + n * 2.5, 1.0)).xyz * 0.5 + 0.5;
    vec2 pixel = 1.2 / vec2(textureSize(shadows, 0));
    vec2 around[5] = vec2[](vec2(0.0), vec2(1.0, 0.4), vec2(-0.4, 1.0), vec2(-1.0, -0.4),
                            vec2(0.4, -1.0));
    float sum = 0.0;
    for (int i = 0; i < 5; ++i)
        sum += at.z - 0.0008 < texture(shadows, at.xy + around[i] * pixel).r ? 0.2 : 0.0;
    return sum;
}
)") + SHADING + "void main() { result = shade(eye); }";

// Triangles in the memory of the graphics card.
class Buffer {
public:
    void create(unsigned shader, const Vertex* vertices, int count, bool changes) {
        array_ = rlLoadVertexArray();
        rlEnableVertexArray(array_);
        buffer_ = rlLoadVertexBuffer(vertices, count * int(sizeof(Vertex)), changes);
        auto field = [&](const char* name, int size, int type, size_t offset) {
            const int place = rlGetLocationAttrib(shader, name);
            rlSetVertexAttribute(place, size, type, type == RL_UNSIGNED_BYTE, sizeof(Vertex),
                                 int(offset));
            rlEnableVertexAttribute(place);
        };
        field("a_place", 3, RL_FLOAT, offsetof(Vertex, place));
        field("a_normal", 3, RL_FLOAT, offsetof(Vertex, normal));
        field("a_paint", 4, RL_UNSIGNED_BYTE, offsetof(Vertex, rgba));
        field("a_surface", 4, RL_UNSIGNED_BYTE, offsetof(Vertex, surface));
        rlDisableVertexArray();
    }
    void change(const Vertex* vertices, int count) {
        rlUpdateVertexBuffer(buffer_, vertices, count * int(sizeof(Vertex)), 0);
    }
    void draw(int first, int end) const {
        if (end == first)
            return;
        rlEnableVertexArray(array_);
        rlDrawVertexArray(first, end - first);
        rlDisableVertexArray();
    }

private:
    unsigned array_ = 0, buffer_ = 0;
};

class Scene {
public:
    explicit Scene(const Sheet& sheet) : parts_(build_rig(sheet)), moving_(MOST_MOVING) {
        for (const Part& part : parts_) {
            low_ = std::min(low_, double(part.centre.y - part.size.y / 2));
            high_ = std::max(high_, double(part.centre.y + part.size.y / 2));
        }
        std::vector<Vertex> still(200000);
        Shapes shapes(still.data(), int(still.size()));
        add_marks(shapes, parts_.data(), int(parts_.size()));
        marks_end_ = shapes.count;
        add_rig(shapes, parts_.data(), int(parts_.size()));
        rig_end_ = shapes.count;
        add_glass(shapes, parts_.data(), int(parts_.size()));
        glass_end_ = shapes.count;

        shader_ = rlLoadShaderCode(VERTEX, FRAGMENT.c_str());
        rig_.create(shader_, still.data(), shapes.count, false);
        changing_.create(shader_, moving_.data(), MOST_MOVING, true);
        draw_shadows();
    }
    double middle() const { return (low_ + high_) / 2; }
    double extent() const { return high_ - low_; }
    int draw_calls = 0;

    void draw(const View& view, const Camera3D& camera, double dt) {
        // Slowed down 20 times: at 50 turns a second nothing could be seen.
        if (view.status && !view.no_data) {
            bottom_angle_ -= float(view.status->bottom_rpm / 60 / 20 * dt * TURN);
            top_angle_ -= float(view.status->top_power / 1000 * 3000 / 60 / 20 * dt * TURN);
        }
        const bool aims = view.status && view.status->target && view.banner().empty();
        Moving now{};
        now.has_ball = view.ball.has_value();
        now.has_ghost = view.ghost.has_value();
        now.has_target = aims;
        now.ball = float(view.ball.value_or(0));
        now.ghost = float(view.ghost.value_or(0));
        now.target = aims ? float(*view.status->target) : 0;
        now.bottom_angle = bottom_angle_;
        now.top_angle = top_angle_;
        now.phase = view.game_phase();
        now.zone = view.status ? view.status->game_zone.value_or(-9) : -9;
        now.in_zone = view.status && view.status->game_in_zone.value_or(false);
        Shapes shapes(moving_.data(), MOST_MOVING);
        const Ranges ends = add_moving(shapes, parts_.data(), int(parts_.size()), now);
        changing_.change(moving_.data(), shapes.count);

        // shade() gives colours multiplied by their cover; solid things cover fully.
        rlSetBlendMode(RL_BLEND_ALPHA_PREMULTIPLY);
        rlEnableShader(shader_);
        set("to_screen", MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection()));
        set("to_lamp", to_lamp_);
        rlSetUniform(rlGetLocationUniform(shader_, "eye"), &camera.position, RL_SHADER_UNIFORM_VEC3,
                     1);
        const int slot = 1;
        rlSetUniform(rlGetLocationUniform(shader_, "shadows"), &slot, RL_SHADER_UNIFORM_INT, 1);
        rlActiveTextureSlot(slot);
        rlEnableTexture(shadows_);

        rig_.draw(0, rig_end_);
        changing_.draw(0, ends.solid);
        // What one sees through, from back to front: the far wall of the tube, the ghost ball, the
        // near wall, the light around the LEDs.
        rlDisableDepthMask();
        rlSetCullFace(RL_CULL_FACE_FRONT);
        rig_.draw(rig_end_, glass_end_);
        rlSetCullFace(RL_CULL_FACE_BACK);
        changing_.draw(ends.solid, ends.ghost);
        rig_.draw(rig_end_, glass_end_);
        changing_.draw(ends.ghost, ends.halo);
        rlEnableDepthMask();
        rlDisableTexture();
        rlActiveTextureSlot(0);
        rlDisableShader();
        rlSetBlendMode(RL_BLEND_ALPHA);
        draw_calls = 6;
    }

private:
    static constexpr int MOST_MOVING = 30000;

    void set(const char* name, const Matrix& value) {
        rlSetUniformMatrix(rlGetLocationUniform(shader_, name), value);
    }

    // Draws the rig once as the main lamp sees it, and keeps how far away everything is. The lamp
    // and the rig never move, so this is done only at the start.
    void draw_shadows() {
        constexpr int SIZE = 2048;
        const Vector3 lamp{-0.4264f, 0.6397f, 0.6397f};  // LAMP in shading.hpp
        const Vector3 centre{60, float(middle()), 0};
        const float reach = float(extent()) * 0.56f;
        const Matrix view =
            MatrixLookAt(Vector3Add(centre, Vector3Scale(lamp, 2000)), centre, {0, 1, 0});
        to_lamp_ = MatrixMultiply(view, MatrixOrtho(-reach, reach, -reach, reach, 500, 3500));

        shadows_ = rlLoadTextureDepth(SIZE, SIZE, false);
        const unsigned target = rlLoadFramebuffer();
        rlFramebufferAttach(target, shadows_, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
        rlEnableFramebuffer(target);
        rlViewport(0, 0, SIZE, SIZE);
        rlEnableDepthTest();
        rlClearScreenBuffers();
        rlEnableShader(shader_);
        set("to_screen", to_lamp_);
        rig_.draw(marks_end_, rig_end_);
        rlDisableShader();
        rlDisableDepthTest();
        rlDisableFramebuffer();
        rlViewport(0, 0, GetRenderWidth(), GetRenderHeight());
    }

    std::vector<Part> parts_;
    std::vector<Vertex> moving_;
    Buffer rig_, changing_;
    unsigned shader_ = 0, shadows_ = 0;
    Matrix to_lamp_{};
    int marks_end_ = 0, rig_end_ = 0, glass_end_ = 0;
    double low_ = 0, high_ = 0;
    float bottom_angle_ = 0, top_angle_ = 0;
};

// The camera: near the tube and following the ball, or far away with the whole rig in view.
struct View3D {
    bool close_up = true;
    double turn = 0.42, tilt = 0.15, zoom = 1, height = 0;

    void mouse() {
        const bool on_scene = GetMouseY() > BAR;
        if (on_scene && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            turn -= GetMouseDelta().x * 0.006;
            tilt = std::clamp(tilt + GetMouseDelta().y * 0.006, -1.4, 1.4);
        }
        zoom = std::clamp(zoom * std::pow(0.9, GetMouseWheelMove()), 0.2, 3.0);
    }
    Camera3D camera(const Scene& scene, const View& view, double dt) {
        double wanted = scene.middle();
        if (close_up && view.ball)
            wanted = *view.ball;
        else if (close_up && view.status && view.status->target)
            wanted = *view.status->target;
        else if (close_up)
            wanted = height;
        height += (wanted - height) * std::min(1.0, dt * 4);
        const double distance = scene.extent() * (close_up ? 0.42 : 2.0) * zoom;
        Camera3D c{};
        c.target = {close_up ? 48.0f : 80.0f, float(height), 0};
        c.position = {float(c.target.x + distance * std::cos(tilt) * std::sin(turn)),
                      float(height + distance * std::sin(tilt)),
                      float(distance * std::cos(tilt) * std::cos(turn))};
        c.up = {0, 1, 0};
        c.fovy = 32;
        return c;
    }
};

// --- Labels over the scene -----------------------------------------------------------------------

struct Tone {
    Color fill, edge, text;
    const char* word;
};
Tone tone_of(CommandLine::State state) {
    switch (state) {
        case CommandLine::ACCEPTED:
            return {colour(0x16342a, 245), colour(0x3fae6a), colour(0x6fd393), "APPLIED"};
        case CommandLine::REFUSED:
            return {colour(0x3a1a1d, 245), colour(0xe05252), colour(0xff8d8d), "REFUSED"};
        case CommandLine::SENT:
            return {colour(0x1f2a3a, 245), colour(0x6b7787), GREY_TEXT, "SENT"};
        default:
            return {colour(0x1f2a3a, 245), colour(0x55606e), colour(0x6b7787), "UPCOMING"};
    }
}

void draw_values(const View& view, const std::string& source, Color source_colour) {
    float x = 16;
    auto chip = [&](std::string text, Color c) {
        for (char& letter : text)
            letter = static_cast<char>(std::toupper(static_cast<unsigned char>(letter)));
        const float width = text_width(text, 14, true) + 24;
        DrawRectangleRounded({x, BAR + 16, width, 26}, 1, 8, c);
        write(text, x + 12, BAR + 22, 14, WHITE, true);
        x += width + 6;
    };
    chip(source, source_colour);
    chip(view.status ? view.status->state : "no status",
         colour(view.fault() ? 0xc62f2f : 0x34404f));
    if (view.status)
        chip(view.status->mode, colour(0x34404f));

    const auto rows = view.rows();
    panel({16, BAR + 52, 320, float(rows.size()) * 26 + 20});
    float y = BAR + 64;
    for (auto& [name, value] : rows) {
        write(name, 30, y, 16, GREY_TEXT);
        write(value, 322, y, 16, WHITE_TEXT, true, 1);
        y += 26;
    }
}

// The whole tube as a bar: where the ball, the ghost ball, the target and the game's zone are.
void draw_gauge(const View& view, const Sheet& sheet, const Config& config) {
    const float bottom = GetScreenHeight() - 24.0f;
    const float height = std::min(420.0f, GetScreenHeight() - BAR - 330.0f);
    const float x = 60;
    if (height < 120)
        return;
    const double tube = sheet.at("tube.length");
    const double low = sheet.at("led.lowest_strip_height");
    const double high = sheet.at("led.highest_strip_height");
    auto y = [&](double mm) {
        return bottom - float(std::clamp(mm / tube, 0.0, 1.0)) * height;
    };
    DrawRectangleRounded({x, y(tube), 22, height}, 1, 8, colour(0xd6efff, 30));
    DrawRectangleRec({x, y(config.usable_max), 22, y(config.usable_min) - y(config.usable_max)},
                     colour(0xd6efff, 26));
    for (int mm = 0; mm <= tube; mm += 200) {
        write(std::to_string(mm / 10), x - 12, y(mm) - 6, 13, colour(0x8a97a8), false, 1);
        DrawLine(int(x) - 8, int(y(mm)), int(x) - 2, int(y(mm)), colour(0x5b6879));
    }
    if (view.game() && view.status->game_phase == "playing" && view.status->game_zone) {
        const double step = (high - low) / 6, zone = low + step * double(*view.status->game_zone);
        const Color c = colour(view.strip_colour(int(*view.status->game_zone)));
        const Rectangle r{x - 4, y(zone + step), 30, y(zone) - y(zone + step)};
        DrawRectangleRec(r, Fade(c, 0.35f));
        DrawRectangleLinesEx(r, 2, c);
    }
    if (view.status && view.status->target)
        DrawRectangleRec({x - 6, y(*view.status->target) - 1.5f, 34, 3}, colour(0xff7a1f));
    if (view.ghost)
        DrawCircle(int(x) + 11, int(y(*view.ghost)), 9, colour(0x4fb3ff, 170));
    if (view.ball)
        DrawCircle(int(x) + 11, int(y(*view.ball)), 9, colour(0xf4f5f2));
}

void draw_commands(const View& view, double now_s) {
    if (view.commands.empty() || GetScreenWidth() < 900)
        return;
    const float width = 410, right = GetScreenWidth() - 16.0f, x = right - width, line_x = x + 91;
    struct Row {
        const CommandLine* command;
        std::vector<std::string> reason;
        float height;
    };
    std::vector<Row> rows;
    float height = 54 + 22;  // heading and the line of the present moment
    for (const CommandLine& c : view.commands) {
        Row row{&c, {}, 30};
        if (c.state == CommandLine::REFUSED) {
            row.reason = wrap(c.reason, 13, 285);
            row.height += 18.0f * row.reason.size();
        }
        height += row.height;
        rows.push_back(row);
    }
    float y = GetScreenHeight() - 16 - height;
    panel({x, y, width, height});
    write("COMMANDS", x + 14, y + 14, 13, GREY_TEXT, true);
    y += 42;
    DrawRectangleRec({line_x - 1, y, 2, height - 54}, colour(0x3a4758));
    bool now_drawn = false;
    auto draw_now = [&] {
        write(format("%.1f", now_s), line_x - 9, y + 3, 13, colour(0xffb054), true, 1);
        DrawRectangleRec({line_x + 7, y + 9, right - line_x - 21, 2}, colour(0xff8a1f));
        y += 22;
        now_drawn = true;
    };
    for (const Row& row : rows) {
        const CommandLine& c = *row.command;
        const Tone tone = tone_of(c.state);
        const bool upcoming = c.state == CommandLine::UPCOMING;
        if (upcoming && !now_drawn)
            draw_now();
        if (!upcoming && c.age_s < 2) {
            DrawRectangleRounded({x + 18, y, width - 32, row.height}, 0.2f, 4,
                                 colour(0xffffff, 20));
        }
        write(format("%.1f s", c.at_s), line_x - 9, y + 7, 13, GREY_TEXT, false, 1);
        if (upcoming)
            DrawRing({line_x, y + 15}, 3, 5, 0, 360, 16, tone.edge);
        else
            DrawCircle(int(line_x), int(y) + 15, 5, tone.edge);
        write(c.text, line_x + 15, y + 6, 16, upcoming ? colour(0x8a97a8) : WHITE_TEXT);
        write(tone.word, right - 20, y + 8, 13, tone.text, true, 1);
        for (size_t i = 0; i < row.reason.size(); ++i)
            write(row.reason[i], line_x + 15, y + 28 + 18 * i, 13, colour(0xc3ccd7));
        y += row.height;
    }
    if (!now_drawn)
        draw_now();
}

// The newest command at the top right, for three seconds.
void draw_toast(const View& view) {
    const CommandLine* newest = nullptr;
    for (const CommandLine& c : view.commands)
        if (c.state != CommandLine::UPCOMING)
            newest = &c;
    if (!newest || newest->age_s > 3)
        return;
    const Tone tone = tone_of(newest->state);
    const std::string title = newest->text + "   " + tone.word;
    const auto reason = newest->state == CommandLine::REFUSED ? wrap(newest->reason, 14, 420)
                                                              : std::vector<std::string>{};
    float width = text_width(title, 20, true);
    for (auto& line : reason)
        width = std::max(width, text_width(line, 14, false));
    const float middle = GetScreenWidth() - 38 - width / 2, y = BAR + 40;
    panel({middle - width / 2 - 22, y, width + 44, 46 + 20.0f * reason.size()}, tone.fill,
          tone.edge);
    write(title, middle, y + 13, 20, WHITE, true, 0.5);
    for (size_t i = 0; i < reason.size(); ++i)
        write(reason[i], middle, y + 40 + 20 * i, 14, colour(0xd5dbe2), false, 0.5);
}

void draw_banner(const View& view) {
    const std::string text = view.banner();
    if (text.empty())
        return;
    const float width = text_width(text, 20, true) + 44, middle = GetScreenWidth() / 2.0f;
    DrawRectangleRounded({middle - width / 2, BAR + 14, width, 40}, 0.4f, 6,
                         colour(view.no_data ? 0x8a5a00 : 0xa32828));
    write(text, middle, BAR + 24, 20, WHITE, true, 0.5);
}

// --- Session file --------------------------------------------------------------------------------

struct Player {
    fs::path file;
    fs::file_time_type changed{};
    RigData data;
    std::string note = "Drop a session file on the window, or fly one with  m4 scenario";
    double position = 0, speed = 1;  // ms since the first message
    bool playing = true;

    double length() const { return std::max(0.0, data.last - data.first); }

    void open(const fs::path& path) {
        file = path;
        std::error_code missing;
        changed = fs::last_write_time(path, missing);
        RigData loaded;
        try {
            std::istringstream lines(read_file(path));
            for (std::string line; std::getline(lines, line);)
                if (!line.empty())
                    loaded.add_log_line(line);
        } catch (const Error& error) {
            note = error.what();
            return;
        }
        if (loaded.used == 0) {
            note = path.filename().u8string() +
                   " is not a session file: it has no message with a receive time";
            return;
        }
        data = std::move(loaded);
        position = 0;
        speed = 1;
        playing = true;
        note = format("%s: %d messages, %.1f s", path.filename().u8string().c_str(), data.used,
                      length() / 1000);
        if (data.unusable)
            note += format(", %d lines skipped", data.unusable);
    }
    void follow() {  // opens the file again when it was written
        std::error_code missing;
        auto now = fs::last_write_time(file, missing);
        if (!file.empty() && !missing && now != changed)
            open(file);
    }
    void advance(double ms) {
        if (!playing || length() <= 0)
            return;
        position = std::fmod(position + ms * speed, length());
    }
    void controls(float x) {
        if (button({x, 8, 70, 32}, playing ? "Pause" : "Play") || IsKeyPressed(KEY_SPACE))
            playing = !playing;
        const Rectangle bar{x + 84, 21, std::max(80.0f, GetScreenWidth() - x - 330), 6};
        const Rectangle touch{bar.x - 6, 8, bar.width + 12, 32};
        static bool dragging = false;
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
            dragging = CheckCollisionPointRec(GetMousePosition(), touch);
        if (dragging && IsMouseButtonDown(MOUSE_BUTTON_LEFT))
            position = std::clamp((GetMouseX() - bar.x) / bar.width, 0.0f, 0.9999f) * length();
        const int arrows = IsKeyPressed(KEY_RIGHT) - IsKeyPressed(KEY_LEFT);
        if (arrows)
            position = std::clamp(position + arrows * 2000.0, 0.0, length());
        const float share = length() > 0 ? float(position / length()) : 0;
        DrawRectangleRounded(bar, 1, 6, colour(0x45525f));
        DrawRectangleRounded({bar.x, bar.y, bar.width * share, bar.height}, 1, 6, colour(0x2f86ff));
        DrawCircle(int(bar.x + bar.width * share), 24, 8, colour(0x2f86ff));
        write(format("%.1f / %.1f s", position / 1000, length() / 1000), bar.x + bar.width + 16, 16,
              16, WHITE_TEXT);
        if (button({GetScreenWidth() - 84.0f, 8, 68, 32}, format("%gx", speed)))
            speed = speed >= 4 ? 0.25 : speed * 2;
    }
};

// --- The window ----------------------------------------------------------------------------------

struct Options {
    fs::path file = MODULE_DIR / "demo" / "sessions" / "last_scenario.jsonl";
    std::string live, shot;
    double at = -1, check = 0;
    bool whole_rig = false;
};

int show(const Options& options) {
    const Config config = load_config();
    const Sheet sheet = load_sheet();
    std::optional<LiveLink> link;
    SetTraceLogCallback([](int level, const char* text, va_list) {
        // raylib goes on (and crashes) when there is no screen; a message is more useful.
        if (level < LOG_WARNING || std::string(text).rfind("GLFW: Failed to initialize", 0) != 0)
            return;
        std::cerr << "m4_twin: the window cannot be opened (no screen, or no OpenGL 3.3)\n";
        std::exit(1);
    });
    if (!options.live.empty())
        link.emplace(options.live);
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT | FLAG_VSYNC_HINT);
    InitWindow(1280, 720, "Ultrasonik digital twin");
    SetWindowMinSize(700, 450);
    SetExitKey(KEY_NULL);
    // What the camera sees, in mm; a narrower range draws depth more exactly.
    rlSetClipPlanes(50, 10000);
    Scene scene(sheet);
    View3D view3d;
    view3d.close_up = !options.whole_rig;
    view3d.height = scene.middle();

    Player player;
    RigData live;
    GatewayClock clock;
    if (!link)
        player.open(options.file);
    if (options.at >= 0) {
        player.position = std::min(options.at * 1000, player.length());
        player.playing = false;
    }

    std::vector<double> frame_times;
    int most_calls = 0;
    const double started = GetTime();
    double followed = 0, drawn = started;
    while (!WindowShouldClose()) {
        const double now = GetTime(), dt = now - drawn;
        drawn = now;
        if (now - started > 1) {
            frame_times.push_back(1000 * dt);
            most_calls = std::max(most_calls, scene.draw_calls);
        }

        View view;
        double now_s = 0;
        if (link) {
            for (const std::string& message : link->take()) {
                const int restarts = live.restarts;
                if (!live.add_frame(message))
                    continue;
                if (live.restarts != restarts)
                    clock.reset();
                clock.arrived(live.last, 1000 * GetTime());
            }
            if (clock.known()) {
                const double t = clock.now(1000 * GetTime()) - RigData::DELAY_MS;
                view = live.at(t, false);
                now_s = (t - live.first) / 1000;
                live.forget_before(t - 15000);
            }
        } else {
            if (IsFileDropped()) {
                const FilePathList dropped = LoadDroppedFiles();
                player.open(fs::u8path(dropped.paths[0]));
                UnloadDroppedFiles(dropped);
            }
            if (now - followed > 0.5) {
                player.follow();
                followed = now;
            }
            player.advance(1000 * dt);
            view = player.data.at(player.data.first + player.position, true);
            now_s = player.position / 1000;
        }
        if (options.shot.empty())
            view3d.mouse();

        BeginDrawing();
        ClearBackground(colour(0x0f151f));
        rlDisableColorBlend();
        DrawCircleGradient(GetScreenWidth() / 2, GetScreenHeight() / 2, GetScreenWidth() * 0.62f,
                           colour(0x26344a), colour(0x0f151f));
        rlDrawRenderBatchActive();
        rlEnableColorBlend();
        const Camera3D camera =
            view3d.camera(scene, view, options.shot.empty() ? std::min(dt, 0.1) : 1);
        BeginMode3D(camera);
        scene.draw(view, camera, std::min(dt, 0.1));
        EndMode3D();

        if (!link)
            draw_values(view, "replay", colour(0x7a57d1));
        else if (link->connected())
            draw_values(view, "live", colour(0x1f8a50));
        else
            draw_values(view, "connecting", colour(0x8a5a00));
        draw_gauge(view, sheet, config);
        draw_commands(view, now_s);
        draw_toast(view);
        draw_banner(view);

        DrawRectangle(0, 0, GetScreenWidth(), BAR, colour(0x1c2635));
        DrawLine(0, BAR, GetScreenWidth(), BAR, EDGE);
        write("Ultrasonik twin", 14, 15, 18, WHITE_TEXT, true);
        if (button({170, 8, 96, 32}, view3d.close_up ? "Whole rig" : "Close-up") ||
            IsKeyPressed(KEY_V)) {
            view3d = {!view3d.close_up, 0.42, 0.15, 1, view3d.height};
        }
        if (link)
            write("Live data from " + options.live, 284, 16, 16, GREY_TEXT);
        else
            player.controls(284);
        if (!link)
            write(player.note, GetScreenWidth() - 16.0f, BAR + 10, 14, GREY_TEXT, false, 1);
        EndDrawing();

        if (!options.shot.empty() && now - started > 0.5) {
            Image picture = LoadImageFromScreen();
            ExportImage(picture, options.shot.c_str());
            UnloadImage(picture);
            break;
        }
        if (options.check > 0 && now - started > options.check + 1)
            break;
    }
    if (options.check > 0) {
        std::sort(frame_times.begin(), frame_times.end());
        const double p95 = frame_times[frame_times.size() * 95 / 100];
        std::cout << format("%zu pictures, 95th percentile %.1f ms, %d draw calls\n",
                            frame_times.size(), p95, most_calls);
        CloseWindow();
        return p95 <= 40 && most_calls < 50 ? 0 : 1;
    }
    CloseWindow();
    return 0;
}

}  // namespace

int main(int count, char** values) {
    try {
        Options options;
        for (int i = 1; i < count; ++i) {
            const std::string word = values[i];
            auto next = [&] {
                if (++i == count)
                    throw Error(word + " needs a value");
                return std::string(values[i]);
            };
            if (word == "--live")
                options.live = next();
            else if (word == "--shot")
                options.shot = next();
            else if (word == "--at")
                options.at = std::atof(next().c_str());
            else if (word == "--check")
                options.check = std::atof(next().c_str());
            else if (word == "--rig")
                options.whole_rig = true;
            else if (word.rfind("--", 0) == 0)
                throw Error("unknown option " + word);
            else
                options.file = fs::u8path(word);
        }
        return show(options);
    } catch (const std::exception& error) {
        std::cerr << "m4_twin: " << error.what() << '\n';
        return 1;
    }
}
