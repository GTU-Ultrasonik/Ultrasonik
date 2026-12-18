// The digital twin for a browser page: the same rig and the same messages as the window (twin.cpp),
// drawn small enough for a box of the dashboard. On the left the whole rig, in the middle the ball
// from near, on the right the numbers.
//
// Compiled by clang straight to WebAssembly, like M5's dashboard: no Emscripten, no C or C++
// library. Everything is decided here; twin.js only passes messages in and puts triangles and texts
// on the screen.
#include <stddef.h>
#include <stdint.h>

#include "led_colour.hpp"
#include "uc_json.h"

#define EXPORT extern "C" __attribute__((visibility("default")))
#define IMPORT(name) extern "C" __attribute__((import_module("env"), import_name(name)))

// In clip coordinates; colour bytes R, G, B, A.
struct Vertex {
    float x, y, z, w;
    uint32_t colour;
};

IMPORT("triangles")
void js_triangles(const Vertex* first, int count, int solid, int x, int y, int w, int h);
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

// --- Small mathematics ---------------------------------------------------------------------------

constexpr float PI = 3.14159265f;

float sine(float x) {
    x -= 2 * PI * __builtin_floorf(x / (2 * PI) + 0.5f);  // -pi to pi
    if (x > PI / 2)
        x = PI - x;
    if (x < -PI / 2)
        x = -PI - x;
    const float s = x * x;
    return x * (1 + s * (-1 / 6.0f + s * (1 / 120.0f + s * (-1 / 5040.0f + s / 362880))));
}
float cosine(float x) {
    return sine(x + PI / 2);
}
// Points on a circle of radius 1, worked out once: every round part is made of them.
constexpr int AROUND = 40;  // pieces of a full circle
struct Circle {
    float x[AROUND + 1], y[AROUND + 1];
    Circle() {
        for (int i = 0; i <= AROUND; ++i) {
            x[i] = cosine(2 * PI * i / AROUND);
            y[i] = sine(2 * PI * i / AROUND);
        }
    }
};
const Circle& circle() {
    static const Circle once;
    return once;
}

template <class T>
T smaller(T a, T b) {
    return a < b ? a : b;
}
template <class T>
T larger(T a, T b) {
    return a > b ? a : b;
}

struct Vec {
    float x, y, z;
};
Vec operator+(Vec a, Vec b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
Vec operator-(Vec a, Vec b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Vec operator*(Vec a, float k) {
    return {a.x * k, a.y * k, a.z * k};
}
float dot(Vec a, Vec b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
Vec unit(Vec a) {
    return a * (1 / __builtin_sqrtf(dot(a, a)));
}

// --- Parts of the rig ----------------------------------------------------------------------------

enum { BOX, CYLINDER, WHEEL, SPHERE, RING };  // the order of m4::Shape
struct WebPart {
    const char* name;
    int shape;
    Vec centre, size;
    unsigned colour;
};
#include "twin_parts.h"

bool is(const char* a, const char* b) {
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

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

Vertex vertices[40000];
int vertex_count = 0;
Vec eye, ahead, right, up;  // camera
float zoom_x, zoom_y;

void look(Vec target, float distance, float turn, float tilt, float aspect) {
    constexpr float TAN_HALF_VIEW = 0.28675f;  // 32 degrees from top to bottom
    const Vec from{cosine(tilt) * sine(turn), sine(tilt), cosine(tilt) * cosine(turn)};
    eye = target + from * distance;
    ahead = from * -1;
    right = unit({-ahead.z, 0, ahead.x});
    up = {right.y * ahead.z - right.z * ahead.y, right.z * ahead.x - right.x * ahead.z,
          right.x * ahead.y - right.y * ahead.x};
    zoom_y = 1 / TAN_HALF_VIEW;
    zoom_x = zoom_y / aspect;
}

struct Paint {
    unsigned rgb;
    float glow = 0;
    int alpha = 255;
};

void vertex(Vec p, Vec normal, const Paint& paint) {
    if (vertex_count == int(sizeof vertices / sizeof *vertices))
        return;
    constexpr float NEAR = 50, FAR = 10000;
    const Vec q = p - eye;
    const float depth = dot(q, ahead);
    float light = 0.45f + 0.85f * larger(dot(normal, {0.2873f, 0.7663f, 0.5747f}), 0.0f);
    light += (1 - light) * paint.glow;
    uint32_t colour = uint32_t(paint.alpha) << 24;
    for (int shift = 0; shift <= 16; shift += 8)
        colour |= uint32_t(smaller(255.0f, (paint.rgb >> (16 - shift) & 255) * light)) << shift;
    vertices[vertex_count++] = {dot(q, right) * zoom_x, dot(q, up) * zoom_y,
                                (depth * (FAR + NEAR) - 2 * FAR * NEAR) / (FAR - NEAR), depth,
                                colour};
}

enum Side { BOTH, FAR_WALL, NEAR_WALL };

// Corners a and b lie below, d and c above them.
void quad(Vec a, Vec b, Vec c, Vec d, Vec na, Vec nb, const Paint& paint, Side side = BOTH) {
    if (side != BOTH && (dot(na + nb, eye - a) > 0) != (side == NEAR_WALL))
        return;
    vertex(a, na, paint);
    vertex(b, nb, paint);
    vertex(c, nb, paint);
    vertex(a, na, paint);
    vertex(c, nb, paint);
    vertex(d, na, paint);
}

// A box turned by `angle` around the z axis.
void box(Vec centre, Vec size, const Paint& paint, float angle = 0) {
    const Vec x{cosine(angle), sine(angle), 0}, y{-x.y, x.x, 0}, z{0, 0, 1};
    const Vec axes[3][3] = {{x, y, z}, {y, z, x}, {z, x, y}};
    const float half[3][3] = {
        {size.x, size.y, size.z}, {size.y, size.z, size.x}, {size.z, size.x, size.y}};
    for (int side = 0; side < 6; ++side) {
        const int i = side / 2;
        const Vec n = axes[i][0] * (side % 2 ? 1.0f : -1.0f);
        const Vec middle = centre + n * (half[i][0] / 2);
        const Vec u = axes[i][1] * (half[i][1] / 2), v = axes[i][2] * (half[i][2] / 2);
        quad(middle - u - v, middle + u - v, middle + u + v, middle - u + v, n, n, paint);
    }
}

// A cylinder along y, or along z for a wheel.
void cylinder(Vec centre, Vec size, bool wheel, const Paint& paint, bool caps = true,
              Side side = BOTH) {
    const Circle& c = circle();
    const float radius = size.x / 2, half = (wheel ? size.z : size.y) / 2;
    const Vec axis = wheel ? Vec{0, 0, 1} : Vec{0, 1, 0};
    auto around = [&](int i) {
        return wheel ? Vec{c.x[i], c.y[i], 0} : Vec{c.x[i], 0, c.y[i]};
    };
    Vec n = around(0);
    for (int i = 1; i <= AROUND; ++i) {
        const Vec m = around(i), a = centre + n * radius, b = centre + m * radius, h = axis * half;
        quad(a - h, b - h, b + h, a + h, n, m, paint, side);
        for (float end = -1; caps && end <= 1; end += 2) {
            vertex(centre + h * end, axis * end, paint);
            vertex(a + h * end, axis * end, paint);
            vertex(b + h * end, axis * end, paint);
        }
        n = m;
    }
}

void sphere(Vec centre, float radius, const Paint& paint, Side side = BOTH) {
    constexpr int STEP = 2;  // every second point of the circle is enough for a ball
    constexpr int CORNERS[] = {0, 1, 2, 0, 2, 3};
    const Circle& c = circle();
    // `ring` goes from the south pole (0) to the north pole (AROUND / 2).
    auto at = [&](int ring, int i) {
        return Vec{c.y[ring] * c.x[i], -c.x[ring], c.y[ring] * c.y[i]};
    };
    for (int ring = 0; ring < AROUND / 2; ring += STEP) {
        for (int i = 0; i < AROUND; i += STEP) {
            const Vec n[4] = {at(ring, i), at(ring, i + STEP), at(ring + STEP, i + STEP),
                              at(ring + STEP, i)};
            if (side == NEAR_WALL && dot(n[0] + n[2], eye - centre) <= 0)
                continue;
            for (int k : CORNERS)
                vertex(centre + n[k] * radius, n[k], paint);
        }
    }
}

// --- The picture ---------------------------------------------------------------------------------

struct Picture {
    bool has_ball, has_ghost, data;
    float ball, ghost;
};

float bottom_angle = 0, top_angle = 0, turn = 0.19f, tilt = 0.1f, followed = 500;

void draw_scene(const Picture& picture, int x, int y, int w, int h) {
    vertex_count = 0;
    int led = 0;
    auto impeller = [](const WebPart& blower, float angle) {
        const float radius = blower.size.x * 0.36f, front = blower.size.z / 2;
        cylinder({0, blower.centre.y, front + 1}, {2 * radius, 2 * radius, 2}, true, {0x30363f});
        for (int blade = 0; blade < 6; ++blade) {
            const float a = angle + blade * PI / 3, r = radius * 0.62f;
            box({r * cosine(a), blower.centre.y + r * sine(a), front + 4}, {r, 5, 3}, {0xd8dde3, 1},
                a);
        }
    };
    const bool calm = picture.data && !status.fault;
    for (const WebPart& part : PARTS) {
        Vec centre = part.centre;
        if (is(part.name, "led")) {
            box(centre, part.size,
                {m4::led_colour(status.phase, status.zone, status.in_zone, led++ / 8), 1});
        } else if (is(part.name, "ball")) {
            if (picture.has_ball)
                sphere({0, picture.ball, 0}, part.size.x / 2, {part.colour, 0.5f});
        } else if (is(part.name, "target")) {
            if (calm && status.has_target)
                cylinder({0, status.target, 0}, part.size, false, {part.colour, 1}, false);
        } else if (is(part.name, "ghost") || is(part.name, "tube-inner") ||
                   is(part.name, "tube-outer")) {
            continue;  // seen through: drawn below
        } else if (part.shape == BOX) {
            box(centre, part.size, {part.colour});
        } else if (part.shape == RING) {
            cylinder(centre, part.size, false, {part.colour, 1}, false);
        } else {
            cylinder(centre, part.size, part.shape == WHEEL, {part.colour});
            if (is(part.name, "bottom-blower"))
                impeller(part, bottom_angle);
            if (is(part.name, "top-blower"))
                impeller(part, top_angle);
        }
    }
    const int solid = vertex_count;
    for (const WebPart& part : PARTS) {
        if (is(part.name, "ghost") && picture.has_ghost)
            sphere({0, picture.ghost, 0}, part.size.x / 2, {part.colour, 0.5f, 125}, NEAR_WALL);
        if (is(part.name, "tube-inner"))
            cylinder(part.centre, part.size, false, {part.colour, 0.3f, 60}, false, FAR_WALL);
        if (is(part.name, "tube-outer"))
            cylinder(part.centre, part.size, false, {part.colour, 0.3f, 60}, false, NEAR_WALL);
    }
    js_triangles(vertices, vertex_count, solid, x, y, w, h);
}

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
    } rows[6] = {{"Ball", {}, 0xff8a1f}, {"Ghost ball", {}, 0x4fb3ff}, {"Model gap", {}, WHITE},
                 {"Target", {}, WHITE},  {"Bottom blower", {}, WHITE}, {"Top blower", {}, WHITE}};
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
        bottom_angle -= status.rpm / 60 / 20 * dt * 2 * PI;
        top_angle -= status.top_power / 1000 * 3000 / 60 / 20 * dt * 2 * PI;
    }
    const float wanted = picture.has_ball ? picture.ball : 500;
    followed += (wanted - followed) * smaller(1.0f, dt * 4);

    float low = 1e9f, high = -1e9f;
    for (const WebPart& part : PARTS) {
        low = smaller(low, part.centre.y - part.size.y / 2);
        high = larger(high, part.centre.y + part.size.y / 2);
    }
    const int whole = smaller(h * 4 / 5, w / 3);
    const int near = larger(0, smaller(h * 5 / 2, w - whole - 320));
    look({80, (low + high) / 2, 0}, (high - low) * 2.0f, turn, tilt, float(whole) / h);
    draw_scene(picture, 0, 0, whole, h);
    if (near > 60) {
        look({40, followed, 0}, 420, turn, tilt, float(near) / h);
        draw_scene(picture, whole, 0, near, h);
    }
    const int x = whole + (near > 60 ? near : 0) + 16;
    draw_numbers(picture, x, w - x, h);
}
