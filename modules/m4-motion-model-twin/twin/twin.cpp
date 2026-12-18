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
in vec3 vertexPosition; in vec3 vertexNormal;
uniform mat4 mvp; uniform mat4 matNormal;
out vec3 normal;
void main() { normal = normalize((matNormal * vec4(vertexNormal, 0.0)).xyz); gl_Position = mvp * vec4(vertexPosition, 1.0); })";
const char* const FRAGMENT = R"(#version 330
in vec3 normal;
uniform vec4 colDiffuse; uniform float glow;
out vec4 color;
void main() {
    float light = 0.45 + 0.85 * max(dot(normalize(normal), normalize(vec3(0.3, 0.8, 0.6))), 0.0);
    color = vec4(colDiffuse.rgb * mix(light, 1.0, glow), colDiffuse.a);
})";

class Scene {
public:
    explicit Scene(const Sheet& sheet) : parts_(build_rig(sheet)) {
        material_ = LoadMaterialDefault();
        material_.shader = LoadShaderFromMemory(VERTEX, FRAGMENT);
        glow_ = GetShaderLocation(material_.shader, "glow");
        // Unit shapes; every part is one of them, stretched to its size.
        meshes_[Shape::BOX] = GenMeshCube(1, 1, 1);
        meshes_[Shape::CYLINDER] = meshes_[Shape::WHEEL] = GenMeshCylinder(0.5, 1, 48);
        meshes_[Shape::SPHERE] = GenMeshSphere(0.5, 24, 32);
        for (const Part& part : parts_) {
            low_ = std::min(low_, part.centre.y - part.size.y / 2);
            high_ = std::max(high_, part.centre.y + part.size.y / 2);
        }
    }
    double middle() const { return (low_ + high_) / 2; }
    double extent() const { return high_ - low_; }
    int draw_calls = 0;

    void draw(const View& view, double dt) {
        draw_calls = 0;
        // Slowed down 20 times: at 50 turns a second nothing could be seen.
        if (view.status && !view.no_data) {
            bottom_angle_ -= view.status->bottom_rpm / 60 / 20 * dt * 360;
            top_angle_ -= view.status->top_power / 1000 * 3000 / 60 / 20 * dt * 360;
        }
        int led = 0;
        for (const Part& part : parts_) {
            if (part.name == "led") {  // drawn together in one go
                DrawCubeV(at(part), vector(part.size), colour(view.strip_colour(led++ / 8)));
            } else if (part.name == "ball") {
                if (view.ball)
                    draw_part(part, *view.ball, 255, 0.5f);
            } else if (part.name == "target") {
                if (view.status && view.status->target && view.banner().empty())
                    draw_part(part, *view.status->target, 255, 1);
            } else if (part.name == "ghost") {
                if (view.ghost) {
                    rlDisableDepthMask();
                    draw_part(part, *view.ghost, 115, 0.5f);
                    rlDrawRenderBatchActive();
                    rlEnableDepthMask();
                }
            } else if (part.name == "tube-inner" || part.name == "tube-outer") {
                // The far wall, then the near wall.
                rlDisableDepthMask();
                rlSetCullFace(part.name == "tube-inner" ? RL_CULL_FACE_FRONT : RL_CULL_FACE_BACK);
                draw_part(part, part.centre.y, 66, 0.3f);
                rlSetCullFace(RL_CULL_FACE_BACK);
                rlEnableDepthMask();
            } else {
                draw_part(part, part.centre.y, 255, part.name == "mark" ? 1 : 0);
                if (part.name == "bottom-blower")
                    draw_impeller(part, bottom_angle_);
                if (part.name == "top-blower")
                    draw_impeller(part, top_angle_);
            }
        }
        ++draw_calls;  // the LEDs, rings and blades
    }

private:
    static Vector3 vector(const Point& p) { return {float(p.x), float(p.y), float(p.z)}; }
    static Vector3 at(const Part& part) { return vector(part.centre); }

    void draw_part(const Part& part, double height, int alpha, float glow) {
        if (part.shape == Shape::RING)
            return draw_ring(part, height);
        Matrix m = MatrixScale(float(part.size.x), float(part.size.y), float(part.size.z));
        if (part.shape == Shape::WHEEL) {
            m = MatrixScale(float(part.size.x), float(part.size.z), float(part.size.y));
            m = MatrixMultiply(MatrixMultiply(m, MatrixTranslate(0, float(-part.size.z / 2), 0)),
                               MatrixRotateX(PI / 2));
        } else if (part.shape == Shape::CYLINDER) {  // raylib's cylinder stands on y = 0
            m = MatrixMultiply(m, MatrixTranslate(0, float(-part.size.y / 2), 0));
        }
        m = MatrixMultiply(
            m, MatrixTranslate(float(part.centre.x), float(height), float(part.centre.z)));
        material_.maps[MATERIAL_MAP_DIFFUSE].color = colour(part.colour, alpha);
        SetShaderValue(material_.shader, glow_, &glow, SHADER_UNIFORM_FLOAT);
        DrawMesh(meshes_[part.shape], material_, m);
        ++draw_calls;
    }

    // A band around the tube: short walls, seen from both sides.
    void draw_ring(const Part& part, double height) {
        const float r = float(part.size.x / 2);
        const float low = float(height - part.size.y / 2);
        const float high = float(height + part.size.y / 2);
        const Color c = colour(part.colour);
        for (int i = 0; i < 48; ++i) {
            const float a = 2 * PI * i / 48, b = 2 * PI * (i + 1) / 48;
            const Vector3 a0{r * cosf(a), low, r * sinf(a)};
            const Vector3 a1{a0.x, high, a0.z};
            const Vector3 b0{r * cosf(b), low, r * sinf(b)};
            const Vector3 b1{b0.x, high, b0.z};
            DrawTriangle3D(a0, a1, b0, c);
            DrawTriangle3D(b0, a1, b1, c);
            DrawTriangle3D(a0, b0, a1, c);
            DrawTriangle3D(b0, b1, a1, c);
        }
    }

    void draw_impeller(const Part& blower, double angle) {
        const double radius = blower.size.x * 0.36, front = blower.size.z / 2;
        draw_part({"hub", Shape::WHEEL, {0, 0, front + 1}, {2 * radius, 2 * radius, 2}, 0x30363f},
                  blower.centre.y, 255, 0);
        for (int blade = 0; blade < 6; ++blade) {
            rlPushMatrix();
            rlTranslatef(0, float(blower.centre.y), float(front + 4));
            rlRotatef(float(angle + 60 * blade), 0, 0, 1);
            DrawCubeV({float(radius * 0.62), 0, 0}, {float(radius * 0.62), 5, 3}, colour(0xd8dde3));
            rlPopMatrix();
        }
    }

    std::vector<Part> parts_;
    std::map<Shape, Mesh> meshes_;
    Material material_{};
    int glow_ = 0;
    double low_ = 0, high_ = 0, bottom_angle_ = 0, top_angle_ = 0;
};

// The camera: near the tube and following the ball, or far away with the whole rig in view.
struct View3D {
    bool close_up = true;
    double turn = 0.19, tilt = 0.1, zoom = 1, height = 0;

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
        const double distance = scene.extent() * (close_up ? 0.63 : 2.1) * zoom;
        Camera3D c{};
        c.target = {close_up ? 60.0f : 80.0f, float(height), 0};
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
        DrawRectangleRec({x - 6, y(*view.status->target) - 1.5f, 34, 3}, WHITE);
    if (view.ghost)
        DrawCircle(int(x) + 11, int(y(*view.ghost)), 9, colour(0x4fb3ff, 170));
    if (view.ball)
        DrawCircle(int(x) + 11, int(y(*view.ball)), 9, colour(0xff8a1f));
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

// The newest command in the middle of the window, for three seconds.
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
    const float middle = GetScreenWidth() / 2.0f, y = BAR + 64;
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
        ClearBackground(colour(0x141c2b));
        BeginMode3D(view3d.camera(scene, view, options.shot.empty() ? std::min(dt, 0.1) : 1));
        scene.draw(view, std::min(dt, 0.1));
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
            view3d = {!view3d.close_up, 0.19, 0.1, 1, view3d.height};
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
