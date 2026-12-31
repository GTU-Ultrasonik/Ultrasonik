// The digital twin for a browser page: the same rig and the same messages as the window (twin.cpp),
// drawn for a wide, low box of the dashboard: the numbers on the left, then the flight of the last
// seconds, the ball in its tube and the board.
//
// Compiled by clang straight to WebAssembly, like M5's dashboard: no Emscripten, no C or C++
// library. Everything is decided here; twin.js only passes messages in and puts triangles and texts
// on the screen.
#include <stddef.h>
#include <stdint.h>

#include "bake.hpp"
#include "colours.hpp"
#include "hand.hpp"
#include "shading.hpp"
#include "shapes.hpp"
#include "uc_json.h"

#define EXPORT extern "C" __attribute__((visibility("default")))
// For everything that is kept between two calls. If clang had to run code to set it up, that code
// would run again at every call from the page; with this it refuses to compile instead.
#define KEPT [[clang::require_constant_initialization]]
#define IMPORT(name) extern "C" __attribute__((import_module("env"), import_name(name)))

using namespace m4;

// What twin.js does for this program.
enum Program { PAPER_PROGRAM, THIN, CLEAR, OPAQUE, PROGRAMS };  // as in shading.hpp
enum Buffer { STILL, CHANGING };                    // triangles that stay, and those of one picture
enum Faces { SOLID_FACES, FAR_FACES, NEAR_FACES };  // the last two are seen through
IMPORT("shader") void js_shader(Program program, int fragment, const char* text, int length);
IMPORT("fill") void js_fill(Buffer buffer, const Vertex* vertices, int count);
IMPORT("picture") void js_picture(const uint8_t* rgba, int size);
IMPORT("look") void js_look(const float* to_screen, const Vec* eye, const float* ball);
IMPORT("draw") void js_draw(Program program, Buffer buffer, int first, int end, Faces faces);
// Returns where the text ends.
IMPORT("text")
float js_text(const char* text, int length, float x, float y, int size, uint32_t rgb);
IMPORT("bar") void js_bar(float x, float y, float w, float h, uint32_t rgb);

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
    static constexpr int SIZE = 480;
    struct {
        double time, mm;
    } sample[SIZE]{};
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
    bool at(double t, double max_age, float& mm, double close = DELAY_MS) const {
        int i = count - 1;
        while (i >= 0 && sample[i].time > t)
            --i;
        if (i < 0 || t - sample[i].time > max_age)
            return false;
        mm = float(sample[i].mm);
        if (i + 1 < count && sample[i + 1].time - sample[i].time <= close) {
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
    char state[16] = "", mode[16] = "", reason[24] = "";
    float rpm = 0, power = 0, top_power = 0;
    int phase = -1, zone = 0, score = 0;
};

KEPT Heights camera_heights{}, ghost_heights{}, hand_heights{}, targets{};
double hand_mode_at = -1e9;  // the last message that M2 sent in hand mode
KEPT State status;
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
        camera_heights.count = ghost_heights.count = hand_heights.count = targets.count = 0;
        hand_mode_at = -1e9;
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
        // Not in the contract: M2 adds these fields in hand mode.
        if (field("hand_valid") >= 0)
            hand_mode_at = rx;
        if (yes("hand_valid") && number("hand_mm", mm))
            hand_heights.add(rx, mm);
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
        if (uj_str(d, field("mode"), s.mode, sizeof s.mode) < 0)
            s.mode[0] = 0;
        s.has_target = yes("target_valid") && number("target_mm", mm);
        if (s.has_target)
            targets.add(rx, mm);
        number("rpm", s.rpm);
        number("bottom_power_pm", s.power);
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
attribute vec4 a_light;
uniform mat4 to_screen;
varying vec3 place; varying vec3 normal; varying vec4 paint; varying vec4 surface; varying vec4 light;
void main() {
    place = a_place; normal = a_normal; paint = a_paint; surface = a_surface; light = a_light;
    gl_Position = to_screen * vec4(a_place, 1.0);
})";
constexpr const char* FRAGMENT = R"(precision highp float;
varying vec3 place; varying vec3 normal; varying vec4 paint; varying vec4 surface; varying vec4 light;
uniform vec3 eye; uniform sampler2D paper;
vec3 wood(vec3 p);
vec2 paper_light(vec2 at) { vec2 c = texture2D(paper, at).rg; return c * c; }
vec3 board(vec3 p) { return wood(vec3(p.x + 9.0 - p.z, p.y, 9.0)); }
)";
constexpr const char* COLOURS[PROGRAMS] = {
    "void main() { gl_FragColor = shade_paper(); }",
    "void main() { gl_FragColor = shade_thin(eye); }",
    "void main() { gl_FragColor = shade_glass(eye); }",
    "void main() { gl_FragColor = shade_solid(eye); }",
};

KEPT Vertex still[110000]{}, changing[110000]{}, hand_space[30000]{};
int rig_end = 0, marks_end = 0, paper_end = 0, glass_end = 0;
KEPT HandShape hand_shape{};

float depth[256 * 256];
constexpr int PICTURE = 96;  // the light on the paper
KEPT LitPoint points[110000 + PICTURE * PICTURE]{};
uint8_t picture_of_light[PICTURE * PICTURE * 4];

// The soft light, coarser than in the window: the picture is small.
void bake(Vec centre, float reach) {
    constexpr int DIRECTIONS = 64;
    int count = 0;
    for (int i = 0; i < rig_end; ++i)
        points[count++] = {still[i].place, normal_of(still[i]), 0, 0, 0};
    const Paper paper = paper_under(PARTS, PART_COUNT);
    for (int i = 0; i < PICTURE * PICTURE; ++i) {
        LitPoint& point = points[count++];
        point = {};
        point.place =
            paper.at((i % PICTURE + 0.5f) / PICTURE, (i / PICTURE + 0.5f) / PICTURE, point.normal);
    }
    Bake one(depth, 256, centre, reach);
    for (int i = 0; i < DIRECTIONS; ++i)
        one.light(i, DIRECTIONS, still, rig_end, points, count);
    Bake::finish(points, count);
    auto byte = [](float share) {
        return uint8_t(larger(0.0f, smaller(1.0f, share)) * 255);
    };
    for (int i = 0; i < rig_end; ++i) {
        still[i].light[0] = byte(points[i].lamp);
        still[i].light[1] = byte(points[i].around);
    }
    for (int i = 0; i < PICTURE * PICTURE; ++i) {
        const LitPoint& point = points[rig_end + i];
        const float facing = larger(0.0f, dot(point.normal, LAMP));
        picture_of_light[4 * i] = byte(__builtin_sqrtf(point.lamp * facing));
        picture_of_light[4 * i + 1] = byte(__builtin_sqrtf(point.around));
        picture_of_light[4 * i + 3] = 255;
    }
    js_picture(picture_of_light, PICTURE);
}

float turn = 0.42f, tilt = 0.08f;

// The camera looks at `target` and shows `seen` mm from top to bottom. It stands far away: from
// near, so wide a picture would stretch the balls at its ends.
void look(Vec target, float seen, int w, int h, const float* ball) {
    constexpr float NEAR = 100, FAR = 12000;
    constexpr float DISTANCE = 3000;
    const float zoom = 2 * DISTANCE / seen;
    const Vec back{cosine(tilt) * sine(turn), sine(tilt), cosine(tilt) * cosine(turn)};
    const Vec eye = target + back * DISTANCE;
    const Vec right = unit(cross(UP, back)), up = cross(back, right);
    const float wide = zoom * h / w, deep = (FAR + NEAR) / (NEAR - FAR);
    const float to_screen[16] = {right.x * wide,
                                 up.x * zoom,
                                 back.x * deep,
                                 -back.x,  //
                                 right.y * wide,
                                 up.y * zoom,
                                 back.y * deep,
                                 -back.y,  //
                                 right.z * wide,
                                 up.z * zoom,
                                 back.z * deep,
                                 -back.z,  //
                                 -dot(right, eye) * wide,
                                 -dot(up, eye) * zoom,
                                 -dot(back, eye) * deep + 2 * FAR * NEAR / (NEAR - FAR),
                                 dot(back, eye)};
    js_look(to_screen, &eye, ball);
}

// --- The picture ---------------------------------------------------------------------------------

struct Picture {
    bool has_ball, has_ghost, has_target, data, has_hand, hand_mode;
    float ball, ghost, target, hand;
    float hand_cover;  // 0 to 1: a hand that comes or goes fades
};

constexpr float SPEED = 150;  // how far the earlier pictures of the ball move away (mm/s)
constexpr float TUBE = 27;
float bottom_angle = 0, followed = 500;

// The flight of the last seconds: the ways of the model and of the hand as lines, and every 250 ms
// a picture of the ball.
int draw_flight(Shapes& shapes, double now, float length, float thinnest) {
    for (int mm = 0; mm <= 1000; mm += 100)
        shapes.line({-length, float(mm), 0}, {-TUBE, float(mm), 0}, thinnest, 0xffffff, 0, 0.14f);
    auto x = [&](double t) {
        return -float((now - t) / 1000) * SPEED;
    };
    auto cover = [&](double t) {
        return larger(0.0f, 1 + x(t) / length);
    };
    constexpr double STEP = 40, EVERY = 250;
    const double oldest = now - double(length / SPEED) * 1000;
    for (double t = now - STEP; t > oldest; t -= STEP) {
        float a = 0, b = 0;
        if (x(t + STEP) < -TUBE && ghost_heights.at(t, 100, a) &&
            ghost_heights.at(t + STEP, 100, b))
            shapes.line({x(t), a, 0}, {x(t + STEP), b, 0}, thinnest, SKY, cover(t),
                        cover(t + STEP));
        if (x(t + STEP) < -TUBE && hand_heights.at(t, 100, a) && hand_heights.at(t + STEP, 100, b))
            shapes.line({x(t), a, 0}, {x(t + STEP), b, 0}, thinnest, LILAC, cover(t),
                        cover(t + STEP));
    }
    const int lines_end = shapes.count;
    for (double t = __builtin_floor(oldest / EVERY + 1) * EVERY; t < now; t += EVERY) {
        float mm = 0;
        if (x(t) < -TUBE - 20 && camera_heights.at(t, 200, mm))
            shapes.sphere({x(t), mm, 0}, 20, {0xe9e8e3, 0, 0.36f, cover(t), FLASH}, 12);
    }
    return lines_end;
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
        return *this + __builtin_abs(tenths) / 10 + "." + __builtin_abs(tenths) % 10;
    }
};

// Writes on the base line y and returns where the text ends.
float write(const Text& text, float x, float y, int size, uint32_t rgb) {
    return js_text(text.characters, text.length, x, y, size, rgb);
}

Text title(const Picture& picture) {
    if (!picture.data)
        return Text{} + "No data";
    if (status.fault)
        return Text{} + "Fault: " + status.reason;
    if (!status.known)
        return {};
    Text text = Text{} + status.mode;
    if (text.length && text.characters[0] >= 'a' && text.characters[0] <= 'z')
        text.characters[0] -= 'a' - 'A';
    if (status.game && status.phase == 2)
        return text + ", " + status.score + " points";
    const bool runs = status.state[0] == 'r', launches = status.state[0] == 'l';
    return text + ", " + (runs ? "running" : launches ? "launching" : status.state);
}

// The numbers need 118 units of height; in a higher box they stay at the top.
void draw_numbers(const Picture& picture) {
    constexpr float LEFT = 20, NAMES = 196, VALUES = 310;
    const uint32_t tone = !picture.data ? ORANGE_BALL : status.fault ? ALARM : CHALK;
    write(title(picture), LEFT, 30, 16, tone);
    if (picture.has_ball) {
        Text number;
        write(number.centimetres(picture.ball) + " cm", LEFT - 1, 74, 36, CHALK);
    }
    float y = picture.hand_mode ? 24 : 30;  // four rows need more of the height
    auto row = [&](const char* name, const Text& value, uint32_t line) {
        if (line)
            js_bar(NAMES - 24, y - 6, 14, 2, line);
        write(Text{} + name, NAMES, y, 14, CHALK);
        write(value, VALUES, y, 14, CHALK);
        y += 22;
    };
    if (picture.hand_mode) {
        Text text;
        row("Hand", picture.has_hand ? text.centimetres(picture.hand) + " cm" : text + "no hand",
            LILAC);
    }
    if (picture.has_target) {
        Text text;
        row("Target", text.centimetres(picture.target) + " cm", ORANGE_BALL);
    }
    if (picture.has_ghost) {
        Text text;
        row("Model", text.centimetres(picture.ghost) + " cm", SKY);
    }
    if (!picture.data || !status.known)
        return;
    row("Bottom blower", Text{} + int(status.power / 10 + 0.5f) + " %", 0);
}

uj_tok tokens[16384];
char inbox[70000];  // the gateway's largest frame is 64 KB

}  // namespace

// --- Called by twin.js ---------------------------------------------------------------------------

EXPORT void twin_start() {
    auto send = [](int program, int fragment, const char* text) {
        int length = 0;
        while (text[length])
            ++length;
        js_shader(Program(program), fragment, text, length);
    };
    for (int program = 0; program < PROGRAMS; ++program) {
        send(program, 0, VERTEX);
        send(program, 1, FRAGMENT);
        send(program, 1, WOOD_TEXT);
        send(program, 1, SHADING);
        send(program, 1, COLOURS[program]);
    }
    float low = 1e9f, high = -1e9f;
    for (const Solid& part : PARTS) {
        low = smaller(low, part.centre.y - part.size.y / 2);
        high = larger(high, part.centre.y + part.size.y / 2);
    }
    Shapes shapes(still, sizeof still / sizeof *still);
    add_rig(shapes, PARTS, PART_COUNT);
    rig_end = shapes.count;
    bake({60, (low + high) / 2, 0}, (high - low) * 0.56f);
    shapes.piece = 1e9f;
    add_marks(shapes, PARTS, PART_COUNT);
    marks_end = shapes.count;
    add_paper(shapes, paper_under(PARTS, PART_COUNT));
    paper_end = shapes.count;
    add_glass(shapes, PARTS, PART_COUNT);
    glass_end = shapes.count;
    js_fill(STILL, still, glass_end);
    hand_shape.make(hand_space, sizeof hand_space / sizeof *hand_space, 4);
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
    // As in the window (twin.cpp): in front of the paper and above the floor.
    turn = larger(-1.25f, smaller(1.25f, turn - dx * 0.006f));
    tilt = larger(-0.1f, smaller(0.7f, tilt + dy * 0.006f));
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
        // Over USB the board reports ten times a second, over Wi-Fi thirty times.
        picture.has_target = status.has_target && targets.at(t, NO_DATA_AFTER_MS, picture.target, 200);
        constexpr int LOOKS = 12;
        constexpr double FADES_MS = 240;
        float mm = 0;
        int seen = 0;
        for (int i = 0; i < LOOKS; ++i)
            seen += hand_heights.at(t - FADES_MS * i / LOOKS, DELAY_MS, mm);
        picture.hand_mode = last_rx - hand_mode_at < 500;
        picture.has_hand = hand_heights.at(t, DELAY_MS + FADES_MS, picture.hand) && seen > 0;
        picture.hand_cover = float(seen) / LOOKS;
        // slowed down 20 times, as in the window: at 50 turns a second nothing could be seen
        bottom_angle -= status.rpm / 60 / 20 * dt * TURN;
    }
    const float wanted = picture.has_ball ? picture.ball : 500;
    followed += (wanted - followed) * smaller(1.0f, dt * 4);

    Moving now_shown{};
    now_shown.has_ball = picture.has_ball;
    now_shown.has_ghost = picture.has_ghost;
    now_shown.has_target = picture.has_target && !status.fault;
    now_shown.ball = picture.ball;
    now_shown.ghost = picture.ghost;
    now_shown.target = picture.target;
    now_shown.bottom_angle = bottom_angle;
    now_shown.phase = status.phase;
    now_shown.zone = status.zone;
    now_shown.in_zone = status.in_zone;
    const float seen = larger(300.0f, smaller(620.0f, h * 1.6f));  // height of the picture (mm)
    const float pixel = seen / h;
    Shapes shapes(changing, sizeof changing / sizeof *changing);
    const bool solid_hand = picture.has_hand && picture.hand_cover >= 1;
    if (solid_hand)
        hand_shape.add_skin(shapes, picture.hand, 1);
    const Ranges ends = add_moving(shapes, PARTS, PART_COUNT, now_shown);
    int lines_end = shapes.count;
    if (picture.data)  // before the first message there is no time to go back from
        lines_end = draw_flight(shapes, t, smaller(900.0f, pixel * w * 0.42f), pixel * 1.3f);
    if (picture.has_hand) {
        if (!solid_hand)
            hand_shape.add_skin(shapes, picture.hand, picture.hand_cover);
        hand_shape.add_sleeve(shapes, picture.hand, picture.hand_cover);
    }
    js_fill(CHANGING, changing, shapes.count);

    // The tube stands right of the middle: the flight and the numbers need the space on its left.
    const float ball[4] = {0, picture.ball, 0, picture.has_ball ? 20.0f : 0.0f};
    look({-pixel * w * 0.24f, followed, 0}, seen, w, h, ball);
    js_draw(OPAQUE, STILL, 0, marks_end, SOLID_FACES);
    js_draw(OPAQUE, CHANGING, 0, ends.solid, SOLID_FACES);
    js_draw(PAPER_PROGRAM, STILL, marks_end, paper_end, SOLID_FACES);
    // From back to front: the earlier flight, the far wall of the tube, the model's ball, the near
    // wall, the LEDs' light.
    js_draw(THIN, CHANGING, ends.halo, lines_end, NEAR_FACES);
    js_draw(OPAQUE, CHANGING, lines_end, shapes.count, NEAR_FACES);
    js_draw(CLEAR, STILL, paper_end, glass_end, FAR_FACES);
    js_draw(THIN, CHANGING, ends.solid, ends.ghost, NEAR_FACES);
    js_draw(CLEAR, STILL, paper_end, glass_end, NEAR_FACES);
    js_draw(THIN, CHANGING, ends.ghost, ends.halo, NEAR_FACES);
    draw_numbers(picture);
}
