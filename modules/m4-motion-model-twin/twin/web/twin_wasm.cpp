// The digital twin for a browser page: the same rig and the same messages as the window (twin.cpp),
// drawn small enough for a box of the dashboard. On the left the whole rig, in the middle the ball
// from near, on the right the numbers.
//
// Compiled by clang straight to WebAssembly, like M5's dashboard: no Emscripten, no C or C++
// library. Everything is decided here; twin.js only passes messages in and puts triangles and texts
// on the screen.
#include <stddef.h>
#include <stdint.h>

#include "shading.hpp"
#include "shapes.hpp"
#include "uc_json.h"

#define EXPORT extern "C" __attribute__((visibility("default")))
#define IMPORT(name) extern "C" __attribute__((import_module("env"), import_name(name)))

using namespace m4;

// What twin.js does for this program.
enum Buffer { STILL, CHANGING };                    // triangles that stay, and those of one picture
enum Faces { SOLID_FACES, FAR_FACES, NEAR_FACES };  // the last two are seen through
IMPORT("shader") void js_shader(int fragment, const char* text, int length);  // adds text
IMPORT("fill") void js_fill(Buffer buffer, const Vertex* vertices, int count);
IMPORT("look") void js_look(int x, int y, int w, int h, const float* to_screen, const Vec* eye);
IMPORT("draw") void js_draw(Buffer buffer, int first, int end, Faces faces);
IMPORT("text")
void js_text(const char* text, int length, float x, float y, int size, uint32_t rgb, int bold);

// clang calls these two on its own
extern "C" __attribute__((no_builtin)) void* memcpy(void* to, const void* from, size_t n) {
    for (size_t i = 0; i < n; ++i)
        static_cast<char*>(to)[i] = static_cast<const char*>(from)[i];
    return to;
}
extern "C" __attribute__((no_builtin)) void* memset(void* to, int value, size_t n) {
    for (size_t i = 0; i < n; ++i)
        static_cast<char*>(to)[i] = static_cast<char>(value);
    return to;
}

namespace {

template <class T>
T smaller(T a, T b) {
    return a < b ? a : b;
}
template <class T>
T larger(T a, T b) {
    return a > b ? a : b;
}

// --- Parts of the rig ----------------------------------------------------------------------------

#include "twin_parts.h"

constexpr int PART_COUNT = sizeof PARTS / sizeof *PARTS;

// --- Messages over time --------------------------------------------------------------------------

constexpr double DELAY_MS = 100;
constexpr double NO_DATA_AFTER_MS = 3000;
constexpr double GHOST_HIDE_AFTER_MS = 500;
constexpr double RESTART_BACKSTEP_MS = 1000;

struct Heights {  // the last samples, oldest first
    static constexpr int SIZE = 64;
    struct {
        double time, mm;
    } sample[SIZE];
    int count = 0;

    void add(double time, double mm) {
        if (count && time < sample[count - 1].time)
            return;  // late: the twin has passed it already
        if (count == SIZE) {
            for (int i = 1; i < SIZE; ++i)
                sample[i - 1] = sample[i];
            --count;
        }
        sample[count++] = {time, mm};
    }
    // On the line between two samples that are close together; otherwise the last one is held, so
    // the twin never shows motion that was not measured.
    bool at(double t, double max_age, float& mm) const {
        int i = count - 1;
        while (i >= 0 && sample[i].time > t)
            --i;
        if (i < 0 || t - sample[i].time > max_age)
            return false;
        mm = float(sample[i].mm);
        if (i + 1 < count && sample[i + 1].time - sample[i].time <= DELAY_MS) {
            mm += float((sample[i + 1].mm - sample[i].mm) * (t - sample[i].time) /
                        (sample[i + 1].time - sample[i].time));
        }
        return true;
    }
};

struct State {  // the newest status
    double time = 0;
    bool known = false;
    bool flying = false;
    bool fault = false;
    bool has_target = false;
    bool game = false;
    bool in_zone = false;
    char state[16] = "", reason[24] = "";
    float target = 0, rpm = 0, top_power = 0;
    int phase = -1, zone = 0, score = 0;
};

Heights camera_heights, ghost_heights;
State status;
double last_rx = -1, last_arrival = -1e9;
// Local time minus the gateway's time: the least of the last 5 to 10 s, from the message with the
// least delay.
double offset_now = 1e18, offset_before = 1e18, offset_since = 0;

void take(const uj_doc* d, double rx, int m, double now) {
    auto field = [&](const char* name) {
        return uj_get(d, m, name);
    };
    auto number = [&](const char* name, float& out) {
        const int token = field(name);
        if (!uj_is_num(d, token))
            return false;
        out = float(uj_num(d, token));
        return true;
    };
    auto yes = [&](const char* name) {
        const int token = field(name);
        return token >= 0 && d->tok[token].type == UJ_TRUE;
    };
    const int type = field("type");
    const bool height = uj_str_eq(d, type, "height");
    const bool ghost = uj_str_eq(d, type, "model_height");
    const bool state_of_m3 = uj_str_eq(d, type, "status");
    if (!height && !ghost && !state_of_m3)
        return;  // the gateway's own messages say nothing about the rig
    if (rx < last_rx - RESTART_BACKSTEP_MS) {  // the gateway started again, or a replay began anew
        camera_heights.count = ghost_heights.count = 0;
        status = {};
        offset_now = offset_before = 1e18;
        last_rx = -1;
    }
    last_rx = larger(last_rx, rx);
    last_arrival = now;
    if (now - offset_since > 5000) {
        offset_before = offset_now;
        offset_now = 1e18;
        offset_since = now;
    }
    offset_now = smaller(offset_now, now - rx);

    float mm = 0;
    if (height) {
        if (yes("filt_valid") && number("filt_mm", mm))
            camera_heights.add(rx, mm);
    } else if (ghost) {
        if (yes("valid") && number("h_mm", mm))
            ghost_heights.add(rx, mm);
    } else {
        State s;
        s.time = rx;
        const int state = field("state");
        s.known = uj_str(d, state, s.state, sizeof s.state) > 0;
        s.fault = uj_str_eq(d, state, "fault");
        s.flying = uj_str_eq(d, state, "run") || uj_str_eq(d, state, "launch");
        if (uj_str(d, field("fault"), s.reason, sizeof s.reason) < 0)
            s.reason[0] = 0;
        s.has_target = yes("target_valid") && number("target_mm", s.target);
        number("rpm", s.rpm);
        number("top_power_pm", s.top_power);
        s.game = uj_str_eq(d, field("mode"), "game");
        if (s.game) {
            float x = 0;
            s.phase = number("game_phase", x) ? int(x) : 0;
            // M3 does not send the zone yet: without it no strip is marked.
            s.zone = number("game_zone", x) ? int(x) : -9;
            s.score = number("game_score", x) ? int(x) : 0;
            s.in_zone = yes("game_in_zone");
        }
        status = s;
    }
}

// --- 3D drawing ----------------------------------------------------------------------------------

constexpr const char* VERTEX = R"(
attribute vec3 a_place; attribute vec3 a_normal; attribute vec4 a_paint; attribute vec4 a_surface;
uniform mat4 to_screen;
varying vec3 place; varying vec3 normal; varying vec4 paint; varying vec4 surface;
void main() {
    place = a_place; normal = a_normal; paint = a_paint; surface = a_surface;
    gl_Position = to_screen * vec4(a_place, 1.0);
})";
// The picture is small: the main lamp throws no shadows here.
constexpr const char* FRAGMENT = R"(precision highp float;
varying vec3 place; varying vec3 normal; varying vec4 paint; varying vec4 surface;
uniform vec3 eye;
float lit(vec3 place, vec3 normal) { return 1.0; }
)";
constexpr const char* FRAGMENT_END = "void main() { gl_FragColor = shade(eye); }";

Vertex still[60000], changing[14000];
int rig_end = 0, glass_end = 0;
Ranges ends;

// Looks at `target` from `distance` away.
void look(Vec target, float distance, float turn, float tilt, int x, int w, int h) {
    constexpr float NEAR = 50, FAR = 10000;
    constexpr float ZOOM = 3.4874f;  // 32 degrees from top to bottom
    const Vec back{cosine(tilt) * sine(turn), sine(tilt), cosine(tilt) * cosine(turn)};
    const Vec eye = target + back * distance;
    const Vec right = unit(cross(UP, back)), up = cross(back, right);
    const float wide = ZOOM * h / w, deep = (FAR + NEAR) / (NEAR - FAR);
    const float to_screen[16] = {right.x * wide,
                                 up.x * ZOOM,
                                 back.x * deep,
                                 -back.x,  //
                                 right.y * wide,
                                 up.y * ZOOM,
                                 back.y * deep,
                                 -back.y,  //
                                 right.z * wide,
                                 up.z * ZOOM,
                                 back.z * deep,
                                 -back.z,  //
                                 -dot(right, eye) * wide,
                                 -dot(up, eye) * ZOOM,
                                 -dot(back, eye) * deep + 2 * FAR * NEAR / (NEAR - FAR),
                                 dot(back, eye)};
    js_look(x, 0, w, h, to_screen, &eye);
    js_draw(STILL, 0, rig_end, SOLID_FACES);
    js_draw(CHANGING, 0, ends.solid, SOLID_FACES);
    // From back to front: the far wall of the tube, the ghost ball, the near wall, the LEDs' light.
    js_draw(STILL, rig_end, glass_end, FAR_FACES);
    js_draw(CHANGING, ends.solid, ends.ghost, NEAR_FACES);
    js_draw(STILL, rig_end, glass_end, NEAR_FACES);
    js_draw(CHANGING, ends.ghost, ends.halo, NEAR_FACES);
}

// --- The picture ---------------------------------------------------------------------------------

struct Picture {
    bool has_ball, has_ghost, data;
    float ball, ghost;
};

float bottom_angle = 0, top_angle = 0, turn = 0.42f, tilt = 0.15f, followed = 500;

struct Text {
    char characters[64];
    int length = 0;
    Text& operator+(const char* s) {
        while (*s && length < 63)
            characters[length++] = *s++;
        return *this;
    }
    Text& operator+(int number) {
        char digits[12];
        int n = 0;
        if (number < 0) {
            *this + "-";
            number = -number;
        }
        do {
            digits[n++] = char('0' + number % 10);
        } while (number /= 10);
        while (n && length < 63)
            characters[length++] = digits[--n];
        return *this;
    }
    Text& centimetres(float mm) {
        const int tenths = int(mm < 0 ? mm - 0.5f : mm + 0.5f);
        if (tenths < 0)
            *this + "-";
        return *this + __builtin_abs(tenths) / 10 + "." + __builtin_abs(tenths) % 10 + " cm";
    }
};

void write(const Text& text, float x, float y, int size, uint32_t rgb, bool bold = false) {
    js_text(text.characters, text.length, x, y, size, rgb, bold);
}

void draw_numbers(const Picture& picture, int x, int w, int h) {
    constexpr uint32_t GREY = 0x93a0b1, WHITE = 0xeef2f6, RED = 0xff6b6b, YELLOW = 0xffc857;
    Text head;
    if (!picture.data)
        head + "NO DATA";
    else if (status.fault)
        head + "FAULT: " + status.reason;
    else if (status.game && status.phase == 2)
        head + "game, score " + status.score;
    else
        head + status.state;
    write(head, x, 20, 15, !picture.data ? YELLOW : status.fault ? RED : WHITE, true);

    struct Row {
        const char* name;
        Text value;
        uint32_t colour;
    } rows[6] = {{"Ball", {}, WHITE},      {"Ghost ball", {}, 0x4fb3ff}, {"Model gap", {}, WHITE},
                 {"Target", {}, 0xff8a3d}, {"Bottom blower", {}, WHITE}, {"Top blower", {}, WHITE}};
    if (picture.has_ball)
        rows[0].value.centimetres(picture.ball);
    if (picture.has_ghost)
        rows[1].value.centimetres(picture.ghost);
    if (picture.has_ball && picture.has_ghost)
        rows[2].value + int(__builtin_fabsf(picture.ghost - picture.ball) + 0.5f) + " mm";
    if (picture.data && status.has_target)
        rows[3].value.centimetres(status.target);
    if (picture.data && status.known) {
        rows[4].value + int(status.rpm) + " rpm";
        rows[5].value + int(status.top_power / 10) + " %";
    }
    // As many lines as the box is high; the rest goes into a second column.
    const int lines = larger(1, smaller(6, (h - 34) / 20));
    for (int i = 0; i < 6; ++i) {
        const int column = i / lines;
        if (column * 210 + 200 > w && column)
            break;
        const float left = float(x + column * 210), y = float(44 + 20 * (i % lines));
        write(Text{} + rows[i].name, left, y, 13, GREY);
        write(rows[i].value.length ? rows[i].value : Text{} + "-", left + 104, y, 13,
              rows[i].colour, true);
    }
}

uj_tok tokens[16384];
char inbox[70000];  // the gateway's largest frame is 64 KB

}  // namespace

// --- Called by twin.js ---------------------------------------------------------------------------

EXPORT void twin_start() {
    auto send = [](int fragment, const char* text) {
        int length = 0;
        while (text[length])
            ++length;
        js_shader(fragment, text, length);
    };
    send(0, VERTEX);
    send(1, FRAGMENT);
    send(1, SHADING);
    send(1, FRAGMENT_END);
    Shapes shapes(still, sizeof still / sizeof *still);
    add_marks(shapes, PARTS, PART_COUNT);
    add_rig(shapes, PARTS, PART_COUNT);
    rig_end = shapes.count;
    add_glass(shapes, PARTS, PART_COUNT);
    glass_end = shapes.count;
    js_fill(STILL, still, glass_end);
}

EXPORT char* twin_inbox(int length) {
    return length <= int(sizeof inbox) ? inbox : nullptr;
}

// A frame of the gateway's WebSocket, written into the inbox: "data" holds several messages,
// "event" one.
EXPORT void twin_frame(int length, double now) {
    uj_doc d;
    if (uj_parse(&d, inbox, size_t(length), tokens, sizeof tokens / sizeof *tokens) != UJ_OK)
        return;
    auto add = [&](int item) {
        const int rx = uj_get(&d, item, "rx"), message = uj_get(&d, item, "msg");
        if (uj_is_num(&d, rx) && message >= 0)
            take(&d, uj_num(&d, rx), message, now);
    };
    const int kind = uj_get(&d, 0, "ws"), items = uj_get(&d, 0, "items");
    if (uj_str_eq(&d, kind, "event"))
        add(0);
    if (!uj_str_eq(&d, kind, "data") || items < 0 || d.tok[items].type != UJ_ARR)
        return;
    for (uint32_t i = 0, token = uint32_t(items) + 1; i < d.tok[items].size;
         ++i, token = d.tok[token].next) {
        add(int(token));
    }
}

EXPORT void twin_turn(float dx, float dy) {
    turn -= dx * 0.006f;
    tilt = larger(-1.4f, smaller(1.4f, tilt + dy * 0.006f));
}

EXPORT void twin_draw(int w, int h, double now) {
    static double drawn = now;
    const float dt = float(smaller(now - drawn, 100.0) / 1000);
    drawn = now;

    Picture picture{};
    const double t = smaller(now - smaller(offset_now, offset_before) - DELAY_MS, last_rx);
    picture.data = now - last_arrival <= NO_DATA_AFTER_MS;
    if (last_rx - status.time > NO_DATA_AFTER_MS)
        status = {};  // heights still come, but the control board is silent
    if (picture.data) {
        picture.has_ball = camera_heights.at(t, NO_DATA_AFTER_MS, picture.ball);
        picture.has_ghost =
            status.flying && ghost_heights.at(t, GHOST_HIDE_AFTER_MS, picture.ghost);
        // slowed down 20 times, as in the window: at 50 turns a second nothing could be seen
        bottom_angle -= status.rpm / 60 / 20 * dt * TURN;
        top_angle -= status.top_power / 1000 * 3000 / 60 / 20 * dt * TURN;
    }
    const float wanted = picture.has_ball ? picture.ball : 500;
    followed += (wanted - followed) * smaller(1.0f, dt * 4);

    float low = 1e9f, high = -1e9f;
    for (const Solid& part : PARTS) {
        low = smaller(low, part.centre.y - part.size.y / 2);
        high = larger(high, part.centre.y + part.size.y / 2);
    }

    Moving now_shown{};
    now_shown.has_ball = picture.has_ball;
    now_shown.has_ghost = picture.has_ghost;
    now_shown.has_target = picture.data && !status.fault && status.has_target;
    now_shown.ball = picture.ball;
    now_shown.ghost = picture.ghost;
    now_shown.target = status.target;
    now_shown.bottom_angle = bottom_angle;
    now_shown.top_angle = top_angle;
    now_shown.phase = status.phase;
    now_shown.zone = status.zone;
    now_shown.in_zone = status.in_zone;
    Shapes shapes(changing, sizeof changing / sizeof *changing);
    ends = add_moving(shapes, PARTS, PART_COUNT, now_shown);
    js_fill(CHANGING, changing, shapes.count);

    const int whole = smaller(h * 4 / 5, w / 3);
    const int near = larger(0, smaller(h * 5 / 2, w - whole - 320));
    look({80, (low + high) / 2, 0}, (high - low) * 2.0f, turn, tilt, 0, whole, h);
    if (near > 60)
        look({40, followed, 0}, 400, turn, tilt, whole, near, h);
    const int x = whole + (near > 60 ? near : 0) + 16;
    draw_numbers(picture, x, w - x, h);
}
