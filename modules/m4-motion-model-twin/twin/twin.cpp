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
#include <rlgl.h>

#include <cstdarg>
#include <iostream>

#include "net.hpp"
#include "panel.hpp"
#include "scene.hpp"

using namespace m4;

namespace {

// The camera: near the tube and following the ball, or far away with the whole rig in view.
struct View3D {
    static constexpr double FIELD = 24;  // degrees from top to bottom
    bool close_up = true;
    double turn = 0.42, tilt = 0.10, zoom = 1, height = 0;
    double side = 0, up = 0;  // how far the middle button moved the picture, in mm
    double seen = 620;        // height of the picture in mm, from the last frame
    bool dragging = false, panning = false;

    void mouse(const panel::Layout& l) {
        if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT))
            dragging = l.mouse.y < l.time.y - 50;
        if (dragging && IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            // About 70 degrees to each side at most: further on the camera goes behind the paper.
            turn = std::clamp(turn - GetMouseDelta().x * 0.006, -1.25, 1.25);
            // From a little below the middle to about 40 degrees from above: further down the camera
            // goes under the floor, further up it looks over the top of the paper.
            tilt = std::clamp(tilt + GetMouseDelta().y * 0.006, -0.1, 0.7);
        }
        // Middle button: the picture follows the mouse, sideways and up and down.
        if (IsMouseButtonPressed(MOUSE_BUTTON_MIDDLE))
            panning = l.mouse.y < l.time.y - 50;
        if (panning && IsMouseButtonDown(MOUSE_BUTTON_MIDDLE)) {
            const double mm_per_pixel = seen / GetScreenHeight();
            // At most half a picture away: the tube never leaves the screen.
            side = std::clamp(side - GetMouseDelta().x * mm_per_pixel, -seen / 2, seen / 2);
            up = std::clamp(up + GetMouseDelta().y * mm_per_pixel, -seen / 2, seen / 2);
        }
        zoom = std::clamp(zoom * std::pow(0.9, GetMouseWheelMove()), 0.2, 3.0);
    }
    Camera3D camera(const Scene& scene, const View& view, double dt) {
        const double turn = this->turn + 0.04 * std::sin(GetTime() * 0.4);  // keeps glass alive
        double wanted = scene.middle();
        if (close_up && view.ball)
            wanted = *view.ball;
        else if (close_up && view.status && view.status->target)
            wanted = *view.status->target;
        else if (close_up)
            wanted = height;
        height += (wanted - height) * std::min(1.0, dt * 4);
        seen = (close_up ? 620 : scene.extent() * 1.42) * zoom;  // height in mm
        const double distance = seen / 2 / std::tan(FIELD / 2 * DEG2RAD);
        // The panning moves the camera and what it looks at together: right of the screen, and up.
        const Vector3 pan = {float(side * std::cos(turn)), float(up), float(-side * std::sin(turn))};
        Camera3D c{};
        // The tube stands right of the middle: the flight needs the space on its left.
        c.target = {float(-0.22 * seen) + pan.x, float(height - 0.10 * seen) + pan.y, pan.z};
        c.position = {float(-0.22 * seen + distance * std::cos(tilt) * std::sin(turn)) + pan.x,
                      float(height + distance * std::sin(tilt)) + pan.y,
                      float(distance * std::cos(tilt) * std::cos(turn)) + pan.z};
        // Never under the floor, however far it is zoomed out or moved down.
        const double floor = scene.middle() - scene.extent() / 2 + 40;
        c.position.y = float(std::max(double(c.position.y), floor));
        c.up = {0, 1, 0};
        c.fovy = float(FIELD);
        return c;
    }
};

// --- Session file --------------------------------------------------------------------------------

struct Player {
    fs::path file;
    fs::file_time_type changed{};
    RigData data;
    std::string note;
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
        note = path.filename().u8string();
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
    void controls(const panel::Layout& l) {
        if (panel::play_button(l, playing) || IsKeyPressed(KEY_SPACE))
            playing = !playing;
        if (panel::speed_button(l, speed))
            speed = speed >= 4 ? 0.25 : speed * 2;
        const int arrows = IsKeyPressed(KEY_RIGHT) - IsKeyPressed(KEY_LEFT);
        if (arrows)
            position = std::clamp(position + arrows * 2000.0, 0.0, length());
        panel::draw_clock(l, format("%.1f s", position / 1000),
                          format("of %.1f s", length() / 1000));
    }
};

// --- The window ----------------------------------------------------------------------------------

constexpr double LIVE_MS = 30000;  // how much of a live flight is shown

struct Options {
    fs::path file = MODULE_DIR / "demo" / "sessions" / "last_scenario.jsonl";
    std::string live, shot;
    double at = -1, check = 0;
    bool whole_rig = false;
};

int show(const Options& options) {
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
    if (const float scale = panel::layout().scale; scale > 1)
        SetWindowSize(int(1280 * scale), int(720 * scale));
    SetWindowMinSize(960, 540);
    SetExitKey(KEY_NULL);
    Scene scene(build_rig(sheet), m4::Model{});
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
    int most_calls = 0, slow_pictures = 0;
    const double started = GetTime();
    double followed = 0, drawn = started;
    while (!WindowShouldClose()) {
        const double now = GetTime(), dt = now - drawn;
        drawn = now;
        if (now - started > 1) {
            frame_times.push_back(1000 * dt);
            most_calls = std::max(most_calls, scene.draw_calls);
        }

        const panel::Layout l = panel::layout();
        View view;
        double shown = 0;  // the moment shown, in the gateway's time (ms)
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
                shown = clock.now(1000 * GetTime()) - RigData::DELAY_MS;
                view = live.at(shown, false);
                live.forget_before(shown - LIVE_MS);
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
            shown = player.data.first + player.position;
            view = player.data.at(shown, true);
        }
        if (options.shot.empty())
            view3d.mouse(l);

        BeginDrawing();
        ClearBackground(BLACK);
        const double step = std::min(dt, 0.1);
        const RigData& data = link ? live : player.data;
        const Camera3D camera = view3d.camera(scene, view, options.shot.empty() ? step : 1);
        // Smooth edges as long as the computer keeps up; it is asked once, at the start.
        slow_pictures += dt > 0.025 ? 1 : 0;
        const bool fine = !options.shot.empty() || slow_pictures < 5;
        scene.draw(data, view, shown, camera, step, fine);

        panel::begin(l);
        if (view3d.close_up)
            panel::draw_scale(l, camera, sheet);
        if (!link && player.length() <= 0)
            panel::draw_hint(l, "Drop a session file here", "Or fly one with: m4 scenario FILE");
        else
            panel::draw_values(l, view, link ? options.live : player.note);
        if (panel::view_button(l, view3d.close_up) || IsKeyPressed(KEY_V))
            view3d = {!view3d.close_up, 0.42, 0.10, 1, view3d.height};
        if (IsKeyPressed(KEY_R))  // back to the first picture of this view
            view3d = {view3d.close_up, 0.42, 0.10, 1, view3d.height};
        if (link) {
            panel::draw_time(l, data, view, shown - LIVE_MS, shown, shown);
            panel::draw_clock(l, "Live", link->connected() ? "connected" : "connecting");
        } else {
            if (auto wanted = panel::draw_time(l, data, view, data.first, data.last, shown))
                player.position = *wanted - data.first;
            player.controls(l);
        }
        panel::end();
        EndDrawing();

        if (!options.shot.empty() && now - started > 0.5) {
            // LoadImageFromScreen() counts the screen's scale twice.
            Image picture{rlReadScreenPixels(GetScreenWidth(), GetScreenHeight()), GetScreenWidth(),
                          GetScreenHeight(), 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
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
