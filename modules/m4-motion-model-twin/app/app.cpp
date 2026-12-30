// The phone app: the rig as in the twin, with a slider beside the tube that moves the ball while
// "Steer from this phone" is on. The same program runs in a window on a computer, for trying it
// out.
//
//   m4_app                    asks for the gateway's address and remembers it
//   m4_app --gateway HOST[:PORT]
#include <raylib.h>

#include <cstdarg>
#include <iostream>

#include "net.hpp"
#include "remote.hpp"
#include "scene.hpp"
#include "text.hpp"

#ifdef __ANDROID__
#include <android/native_activity.h>
#include <android/window.h>
#include <android_native_app_glue.h>
#include <unistd.h>
extern "C" android_app* GetAndroidApp(void);
#endif

using namespace m4;

namespace {

// --- Screen --------------------------------------------------------------------------------------

constexpr float WIDTH = 400, SIDE = 24;  // in units: every phone is 400 units wide
const Color WHITE_TEXT = colour(CHALK), GREY_TEXT = colour(GREY),
            TARGET_ORANGE = colour(ORANGE_BALL), STOP_RED = colour(ALARM), INK = colour(0x141414);

struct Screen {
    float scale = GetScreenWidth() / WIDTH;  // pixels per unit
    float height = GetScreenHeight() / scale;
    Vector2 finger{GetMouseX() / scale, GetMouseY() / scale};
    bool down = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
    bool touched = IsMouseButtonPressed(MOUSE_BUTTON_LEFT);

    bool touches(Rectangle place) const { return touched && CheckCollisionPointRec(finger, place); }
};

bool button(const Screen& screen, const std::string& text, Rectangle place, Color paint,
            Color ink) {
    DrawRectangleRounded(place, 0.36f, 12, paint);
    write(text, place.x + place.width / 2, place.y + place.height / 2 + 7, 20, ink, 0.5f);
    return screen.touches(place);
}

bool toggle(const Screen& screen, const std::string& text, float y, bool on, bool possible) {
    const Rectangle track{WIDTH - SIDE - 58, y - 17, 58, 34};
    write(text, SIDE, y + 6, 18, possible ? WHITE_TEXT : GREY_TEXT);
    DrawRectangleRounded(track, 1, 24, on ? TARGET_ORANGE : colour(0x3a3b3d));
    DrawCircleV({on ? track.x + 41 : track.x + 17, y}, 13.5f, possible ? WHITE_TEXT : GREY_TEXT);
    return possible && screen.touches({0, y - 26, WIDTH, 52});
}

// --- The slider ----------------------------------------------------------------------------------
// It stands beside the tube, so that its handle is as high as the ball it moves.

constexpr float SLIDER = 148, FRONT_SIDE = 12;  // mm: from the axis of the tube; its front

// The twin's rig, with the slider where the board with the game's LEDs stands.
std::vector<Part> build_app_rig(const Sheet& sheet) {
    std::vector<Part> parts;
    for (const Part& part : build_rig(sheet))
        if (!is(part, "board") && !is(part, "strip") && !is(part, "led"))
            parts.push_back(part);
    auto add = [&](const char* name, Vec centre, Vec size, unsigned rgb) {
        parts.push_back({name, Shape::BOX, centre, size, rgb});
    };
    const float low = float(Remote::lowest()), high = float(Remote::highest());
    const float middle = (low + high) / 2, rod = float(sheet.at("frame.rod_distance"));
    const float behind = -float(sheet.at("column.depth")) / 2;
    add("slider", {SLIDER, middle, FRONT_SIDE - 8}, {70, high - low + 84, 16}, 0);
    add("notch", {SLIDER, middle, FRONT_SIDE}, {8, high - low + 20, 4}, 0x050505);
    for (float y : {low + 30, high - 30})
        add("slider-arm", {(rod + SLIDER) / 2, y, behind}, {SLIDER - rod + 16, 20, 14}, 0);
    for (int mm = int(low); mm <= int(high); mm += 50) {
        const float length = mm % 100 ? 7.0f : 13.0f;
        for (float side : {-1.0f, 1.0f})
            add("notch", {SLIDER + side * (28 - length / 2), float(mm), FRONT_SIDE},
                {length, 2.2f, 4}, 0xb9b8b4);
    }
    add("handle", {SLIDER, 0, FRONT_SIDE + 14}, {74, 48, 24}, 0);
    return parts;
}

class Slider {
public:
    // While the finger holds the handle, every new height (whole mm) is sent, at most 60 a second.
    // `height` is where the handle stands now.
    static constexpr double SEND_EVERY_S = 0.015;  // a little under a picture of a 60 Hz screen

    std::optional<double> follow(const Screen& screen, const Camera3D& camera, double height,
                                 bool possible) {
        const double pointed = height_under(screen, camera);
        const Vector2 place = GetWorldToScreenEx({SLIDER, float(height), FRONT_SIDE}, camera,
                                                 int(WIDTH), int(screen.height));
        if (screen.touched && possible && std::fabs(screen.finger.x - place.x) < 48 &&
            std::fabs(screen.finger.y - place.y) < 48) {
            held_by_ = height - pointed;
            sent_ = held_ = height;
        }
        if (!possible)
            held_by_.reset();
        if (!held_by_)
            return {};
        const bool let_go = !screen.down;
        if (let_go)
            held_by_.reset();
        else
            held_ = std::clamp(pointed + *held_by_, Remote::lowest(), Remote::highest());
        if (std::round(held_) == std::round(sent_) ||
            (!let_go && GetTime() - sent_at_ < SEND_EVERY_S)) {
            return {};
        }
        sent_ = held_;
        sent_at_ = GetTime();
        return held_;
    }
    bool is_held() const { return held_by_.has_value(); }
    double held() const { return held_; }

private:
    // The height (mm) on the slider's front at which the finger points. Worked out here from the
    // camera: raylib's GetScreenToWorldRay assumes everything within 1 m, and with the camera 3 m
    // away its answer jumps by a centimetre from one picture to the next.
    static double height_under(const Screen& screen, const Camera3D& camera) {
        const Vector3 eye = camera.position;
        double forward[3] = {camera.target.x - eye.x, camera.target.y - eye.y,
                             camera.target.z - eye.z};
        const double length = std::hypot(forward[0], forward[1], forward[2]);
        for (double& f : forward)
            f /= length;
        // right = forward x up, then up = right x forward; up is (0, 1, 0)
        double right[3] = {-forward[2], 0, forward[0]};
        const double across = std::hypot(right[0], right[2]);
        right[0] /= across;
        right[2] /= across;
        const double up[3] = {right[1] * forward[2] - right[2] * forward[1],
                              right[2] * forward[0] - right[0] * forward[2],
                              right[0] * forward[1] - right[1] * forward[0]};
        const double half = std::tan(camera.fovy / 2 * DEG2RAD);
        const double x = (2 * screen.finger.x / WIDTH - 1) * half * WIDTH / screen.height;
        const double y = (1 - 2 * screen.finger.y / screen.height) * half;
        double ray[3];
        for (int i = 0; i < 3; ++i)
            ray[i] = forward[i] + x * right[i] + y * up[i];
        return eye.y + (FRONT_SIDE - eye.z) / ray[2] * ray[1];
    }

    std::optional<double> held_by_;  // from the finger to the middle of the handle, while held
    double held_ = 0, sent_ = 0, sent_at_ = 0;
};

Camera3D camera_for(const Screen& screen) {
    constexpr double FIELD = 24;
    const double mm = 1.62;  // per unit; the tube is then as long as the screen has room
    const double seen = screen.height * mm, turn = 0.30 + 0.02 * std::sin(GetTime() * 0.4);
    const double distance = seen / 2 / std::tan(FIELD / 2 * DEG2RAD);
    Camera3D camera{};
    camera.target = {-92, float(1030 - seen / 2 + 50 * mm), 0};
    camera.position = {float(camera.target.x + distance * std::sin(turn)), camera.target.y + 60,
                       float(distance * std::cos(turn))};
    camera.up = {0, 1, 0};
    camera.fovy = float(FIELD);
    return camera;
}

// --- The gateway's address -----------------------------------------------------------------------

const fs::path ADDRESS_FILE = MODULE_DIR / "data" / "app_gateway.txt";

std::string saved_address() {
    try {
        return read_file(ADDRESS_FILE);
    } catch (const Error&) {
        return "";  // the first start
    }
}

// Four numbers with dots, then a port after a colon if it is not the usual 8080.
bool is_address(const std::string& text) {
    int part[4], used = 0;
    if (std::sscanf(text.c_str(), "%3d.%3d.%3d.%3d%n", &part[0], &part[1], &part[2], &part[3],
                    &used) != 4 ||
        !std::all_of(part, part + 4, [](int p) { return p >= 0 && p <= 255; }))
        return false;
    const std::string port = text.substr(used);
    if (port.empty())
        return true;
    if (port[0] != ':' || port.size() < 2 || port.size() > 6 ||
        !std::all_of(port.begin() + 1, port.end(), [](char c) { return c >= '0' && c <= '9'; }))
        return false;
    const int number = std::stoi(port.substr(1));
    return number >= 1 && number <= 65535;
}

// Keys for the address. Returns true when it is complete and "Connect" was pressed.
bool ask_address(const Screen& screen, std::string& address) {
    // The phone's own keyboard may have no colon, so the app has its keys, the colon among them.
    const std::string KEYS[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", ".", "0", ":"};
    write("Gateway address", SIDE, 92, 30, WHITE_TEXT);
    write("The computer that runs the gateway,", SIDE, 124, 15, GREY_TEXT);
    write("in the same Wi-Fi; after a colon its port,", SIDE, 144, 15, GREY_TEXT);
    write("if it is not 8080", SIDE, 164, 15, GREY_TEXT);
    const float end = write(address, SIDE, 222, 30, WHITE_TEXT);  // room for 255.255.255.255:65535
    DrawRectangleRec({end + 3, 196, 2, 30},
                     Fade(TARGET_ORANGE, std::fmod(GetTime(), 1) < 0.5 ? 1 : 0));

    std::string pressed;
    const float top = screen.height - 516, wide = (WIDTH - 2 * SIDE) / 3;
    for (int i = 0; i < 12; ++i) {
        const Rectangle key{SIDE + wide * (i % 3) + 5, top + 76.0f * (i / 3) + 5, wide - 10, 66};
        if (button(screen, KEYS[i], key, colour(0x242527), WHITE_TEXT))
            pressed = KEYS[i];
    }
    if (button(screen, "Delete", {SIDE + 5, top + 76.0f * 4 + 5, WIDTH - 2 * SIDE - 10, 66},
               colour(0x242527), WHITE_TEXT))
        pressed = "Delete";
    for (int key = GetCharPressed(); key; key = GetCharPressed())  // a computer's keyboard
        if ((key >= '0' && key <= '9') || key == '.' || key == ':')
            pressed = std::string(1, char(key));
    if (IsKeyPressed(KEY_BACKSPACE))
        pressed = "Delete";
    if (pressed == "Delete")
        address = address.substr(0, address.empty() ? 0 : address.size() - 1);
    else if (address.size() < 21)  // 255.255.255.255:65535
        address += pressed;

    const bool complete = is_address(address);
    const bool connect =
        button(screen, "Connect", {SIDE, screen.height - 108, WIDTH - 2 * SIDE, 56},
               complete ? WHITE_TEXT : colour(0x242527), complete ? INK : GREY_TEXT);
    return complete && (connect || IsKeyPressed(KEY_ENTER));
}

// --- The app -------------------------------------------------------------------------------------

std::string centimetres(double mm) {
    return format("%.1f cm", mm / 10);
}

class App {
public:
    explicit App(const std::string& gateway)
        : scene_(build_app_rig(load_sheet()), m4::Model{}, false), address_(gateway) {
        if (address_.empty())
            address_ = saved_address();
        if (!address_.empty())
            connect();
    }

    void draw() {
        const Screen screen;
        set_text_scale(screen.scale);
        ClearBackground(colour(0x0b0b0b));
        Camera2D units{};
        units.zoom = screen.scale;
        if (!link_) {
            BeginMode2D(units);
            if (ask_address(screen, address_)) {
                write_file(ADDRESS_FILE, address_);
                connect();
            }
            EndMode2D();
            return;
        }

        receive();
        const double now = clock_.known() ? clock_.now(1000 * GetTime()) - RigData::DELAY_MS : 0;
        const View view = clock_.known() ? data_.at(now, false) : View{};
        data_.forget_before(now - 10000);

        const Camera3D camera = camera_for(screen);
        if (auto height = slider_.follow(screen, camera, handle_height(view), remote_.steers()))
            remote_.move_to(*height);
        scene_.handle = Handle{float(handle_height(view)), remote_.steers()};
        const double step = std::min(double(GetFrameTime()), 0.1);
#ifdef __ANDROID__
        const bool fine = false;  // a phone's pixels are small enough
#else
        slow_pictures_ += GetFrameTime() > 0.025f ? 1 : 0;
        const bool fine = slow_pictures_ < 5;
#endif
        scene_.draw(data_, view, now, camera, step, fine);

        BeginMode2D(units);
        draw_values(screen, camera, view);
        draw_controls(screen, view);
        EndMode2D();
        for (const std::string& frame : remote_.take())
            link_->send(frame);
    }

private:
    void connect() {
        const bool has_port = address_.find(':') != std::string::npos;
        link_.emplace("ws://" + address_ + (has_port ? "" : ":8080") + "/ws");
    }

    void receive() {
        for (const std::string& frame : link_->take()) {
            remote_.receive(frame);
            const int restarts = data_.restarts;
            if (!data_.add_frame(frame))
                continue;
            if (data_.restarts != restarts)
                clock_.reset();
            clock_.arrived(data_.last, 1000 * GetTime());
        }
        if (!link_->connected())
            remote_.lost();
    }

    // Under the finger; at the wanted height while this phone steers; otherwise it moves by itself
    // with the target of the dashboard.
    double handle_height(const View& view) const {
        double height = remote_.wanted();
        if (slider_.is_held())
            height = slider_.held();
        else if (!remote_.steers() && view.status && view.status->target)
            height = *view.status->target;
        return std::clamp(height, Remote::lowest(), Remote::highest());
    }

    void draw_values(const Screen& screen, const Camera3D& camera, const View& view) {
        for (int mm = 100; mm < 1000; mm += 100) {
            const Vector2 at =
                GetWorldToScreenEx({31, float(mm), 0}, camera, int(WIDTH), int(screen.height));
            write(std::to_string(mm / 10), at.x, at.y + 4, 12, Fade(WHITE_TEXT, 0.55f));
        }
        std::string title = view.title();
        Color tone = WHITE_TEXT;
        if (!link_->connected()) {
            title = "Connecting";
            tone = GREY_TEXT;
        } else if (!view.banner().empty()) {
            title = view.banner();
            tone = view.fault() ? STOP_RED : TARGET_ORANGE;
        }
        write(title, SIDE, 64, 18, tone);
        if (view.ball)
            write(centimetres(*view.ball), SIDE - 2, 118, 46, WHITE_TEXT);
        if (slider_.is_held() || (view.status && view.status->target)) {
            DrawRectangleRec({SIDE, 141, 18, 2}, TARGET_ORANGE);
            write(centimetres(slider_.is_held() ? slider_.held() : *view.status->target), SIDE + 28,
                  147, 16, WHITE_TEXT);
        }
        const float end = write(address_, SIDE, 178, 13, GREY_TEXT);
        if (screen.touches({0, 158, end + 12, 34})) {
            link_.reset();
            remote_ = Remote();
            data_ = RigData();
            clock_.reset();
        }
    }

    void draw_controls(const Screen& screen, const View& view) {
        const float top = screen.height - 168;
        const Color clear = colour(0x0b0b0b, 0), dark = colour(0x0b0b0b, 235);
        DrawRectangleGradientEx({0, top - 70, WIDTH, 70}, clear, dark, dark, clear);
        DrawRectangleRec({0, top, WIDTH, 168}, dark);

        const bool connected = link_ && link_->connected();
        if (toggle(screen, "Steer from this phone", top + 22, remote_.steers(), connected))
            remote_.steer(!remote_.steers(), view);
        if (remote_.note().empty() || screen.touched)
            note_since_ = GetTime();
        if (GetTime() - note_since_ < 6)
            write(remote_.note(), SIDE, top + 60, 14, TARGET_ORANGE);

        const Rectangle place{SIDE, screen.height - 92, WIDTH - 2 * SIDE, 56};
        if (!connected || !view.status) {
            button(screen, "Stop", place, colour(0x242527), GREY_TEXT);
            return;
        }
        const std::string& state = view.status->state;
        const bool is_stopped = state == "idle";
        const std::string cmd = is_stopped ? "start" : view.fault() ? "reset" : "stop";
        const std::string text = is_stopped ? "Start" : view.fault() ? "Reset" : "Stop";
        if (button(screen, text, place, cmd == "stop" ? STOP_RED : WHITE_TEXT, INK))
            remote_.press(cmd);
    }

    Scene scene_;
    std::string address_;
    std::optional<ControlLink> link_;
    Remote remote_;
    RigData data_;
    GatewayClock clock_;
    Slider slider_;
    double note_since_ = 0;
    [[maybe_unused]] int slow_pictures_ = 0;
};

#ifdef __ANDROID__
// The files in the APK are not ordinary files: copies of them go to the app's own folder.
void unpack_files() {
    ANativeActivity* activity = GetAndroidApp()->activity;
    ANativeActivity_setWindowFlags(activity, AWINDOW_FLAG_KEEP_SCREEN_ON, 0);
    chdir(activity->internalDataPath);
    for (const char* name : {"config/dimension_sheet.json", "twin/fonts/texgyreheros-regular.otf",
                             "twin/fonts/texgyreheros-bold.otf"}) {
        int size = 0;
        unsigned char* bytes = LoadFileData(name, &size);
        write_file(name, std::string(reinterpret_cast<char*>(bytes), size_t(size)));
        UnloadFileData(bytes);
    }
}
#endif

}  // namespace

int main(int count, char** values) {
    try {
        std::string gateway;
        if (count == 3 && std::string(values[1]) == "--gateway")
            gateway = values[2];
        else if (count > 1)
            throw Error("use: m4_app [--gateway HOST[:PORT]]");
        SetTraceLogLevel(LOG_WARNING);
        SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_VSYNC_HINT);
#ifdef __ANDROID__
        InitWindow(0, 0, "Ultrasonik");  // the whole screen
        unpack_files();
#else
        InitWindow(420, 900, "Ultrasonik");
#endif
        SetExitKey(KEY_NULL);
        BeginDrawing();  // the light of the scene takes a moment to work out
        ClearBackground(colour(0x0b0b0b));
        EndDrawing();
        {
            App app(gateway);
            while (!WindowShouldClose()) {
                BeginDrawing();
                app.draw();
                EndDrawing();
            }
        }
        CloseWindow();
        return 0;
    } catch (const std::exception& error) {
        TraceLog(LOG_WARNING, "m4_app: %s", error.what());
        return 1;
    }
}
