/*
 * m3_panel: the live window for the control board (demo and board tests). A person flies the
 * simulated ball; the board is virtual, the real ESP32, or the ESP32 with the real M1.
 *
 *   m3_panel                      choose the board in the window
 *   m3_panel --board [options]    m3_hil's options (ports, --no-m4, --amp ...); starts at once
 *   m3_panel --scenario step      watch an automatic scenario at normal speed
 *   ... --shot FILE.png SECONDS   saves a picture of the window and ends
 *
 * The right side stands in for the M5 operator and M4 (it is NOT the M5 dashboard): commands are
 * the same JSON as M5's, heights go out as M4's target_points, failures are put into the
 * simulated camera and M1. Keys: Up/Down height +-50 mm, S Stop, G Start.
 * Closing the window ends the run; its CSV, JSON and plot are in reports/generated.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hil_run.h"
#include "host.h"
#include "raylib.h"

#define W 1280
#define H 760
#define PX 890 /* the right side */
#define PW 370
#define WINDOW_S 30.0
#define RING 4096u /* 10 ms samples: 40 s */

static const Color INK = {25, 45, 50, 255}, MUTED = {95, 110, 112, 255}, PAPER = {246, 247, 244, 255},
                   LINE = {208, 214, 211, 255}, ACCENT = {19, 100, 81, 255}, ON = {187, 223, 204, 255},
                   BAD = {238, 170, 165, 255};
static const Color SHADE[4] = {{238, 238, 238, 255}, {216, 228, 248, 255}, {216, 240, 216, 255}, {248, 216, 216, 255}};
static Font font;

/* ---- the run, in its own thread; everything here is used under host_lock */
typedef enum { P_CHOOSE, P_OPENING, P_RUNNING, P_ENDED, P_ERROR } phase_t;
static hil_run_t run;
static hil_args_t args;
static phase_t phase = P_CHOOSE;
static bool quit_run, thread_on;
static char error[256];
static hil_sample_t ring[RING];
static unsigned ring_n; /* samples so far */

static void worker(void *unused)
{
    (void)unused;
    static hil_run_t fresh; /* opened without the lock: finding a board takes seconds */
    char err[256] = "";
    bool ok = hil_run_begin(&fresh, &args, err, sizeof err);
    host_lock();
    if (ok) {
        run = fresh;
        run.no_sleep = true;
        run.t0 = host_now_s();
    } else {
        snprintf(error, sizeof error, "%s", err);
    }
    phase = ok ? P_RUNNING : P_ERROR;
    host_unlock();
    double t0 = host_now_s();
    while (ok) {
        host_lock();
        bool more = !quit_run;
        do { /* the virtual board catches up with the clock, the real one does one pass */
            more = more && hil_run_step(&run);
            if (run.have_sample) ring[ring_n++ % RING] = run.sample;
        } while (more && run.link.is_virtual && run.now < host_now_s() - t0);
        if (!more) {
            hil_run_finish(&run);
            phase = P_ENDED;
            ok = false;
        }
        host_unlock();
        host_sleep_ms(1);
    }
    host_lock();
    thread_on = false;
    host_unlock();
}

static void start_run(void)
{
    phase = P_OPENING;
    quit_run = false;
    ring_n = 0;
    thread_on = true;
    if (!host_thread_start(worker, NULL)) {
        thread_on = false;
        phase = P_ERROR;
        snprintf(error, sizeof error, "cannot start a thread");
    }
}

/* ---- drawing */
static void text(const char *s, float x, float y, float size, Color c)
{
    DrawTextEx(font, s, (Vector2){x, y}, size, 0.3f, c);
}

static bool button(float x, float y, float w, const char *label, Color c, bool enabled)
{
    Rectangle r = {x, y, w, 34};
    bool over = enabled && CheckCollisionPointRec(GetMousePosition(), r);
    DrawRectangleRounded(r, 0.25f, 6, over ? ColorBrightness(c, -0.08f) : c);
    DrawRectangleRoundedLinesEx(r, 0.25f, 6, 1.0f, LINE);
    Vector2 s = MeasureTextEx(font, label, 18, 0.3f);
    Color ink = c.r < 100 ? WHITE : INK;
    text(label, x + (w - s.x) / 2, y + (34 - s.y) / 2, 18, enabled ? ink : LINE);
    return over && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
}

typedef struct {
    float y, h;
    double lo, hi, t0, t1;
} axes_t;
#define AX0 64.0f
#define AX1 860.0f
static Vector2 at(const axes_t *a, double t, double v)
{
    v = v < a->lo ? a->lo : v > a->hi ? a->hi : v;
    return (Vector2){AX0 + (AX1 - AX0) * (float)((t - a->t0) / (a->t1 - a->t0)),
                     a->y + a->h * (float)(1.0 - (v - a->lo) / (a->hi - a->lo))};
}

static bool value(const hil_sample_t *s, int what, double *v)
{
    switch (what) {
    case 0: *v = s->meas; return s->have_meas;
    case 1: *v = s->ref; return true;
    case 2: *v = s->board_target; return s->have_target;
    case 3: *v = s->h; return true;
    case 4: *v = s->rpm_cmd; return true;
    default: *v = s->rpm; return true;
    }
}

static void curve(const axes_t *a, unsigned from, int what, Color c, float thick)
{
    bool pen = false;
    Vector2 last = {0, 0};
    for (unsigned i = from; i < ring_n; i += 3) {
        const hil_sample_t *s = &ring[i % RING];
        double v;
        if (!value(s, what, &v)) {
            pen = false;
            continue;
        }
        Vector2 p = at(a, s->t, v);
        if (pen) DrawLineEx(last, p, thick, c);
        last = p;
        pen = true;
    }
}

static void plots(void)
{
    double end = ring_n ? ring[(ring_n - 1) % RING].t : 0.0, t1 = end > WINDOW_S ? end : WINDOW_S;
    axes_t h = {70, 370, 0, 1000, t1 - WINDOW_S, t1}, n = {490, 200, 0, 6000, t1 - WINDOW_S, t1};
    unsigned from = ring_n > RING ? ring_n - RING : 0;
    while (from < ring_n && ring[from % RING].t < h.t0) from++;
    DrawRectangleRec((Rectangle){AX0, h.y, AX1 - AX0, h.h}, WHITE);
    DrawRectangleRec((Rectangle){AX0, n.y, AX1 - AX0, n.h}, WHITE);
    unsigned labels = 0;
    for (int pass = 0; pass < 2; pass++) /* the board's states: shades, then the names over them */
    for (unsigned i = from, k; i < ring_n; i = k) {
        int s = ring[i % RING].state;
        for (k = i + 1; k < ring_n && ring[k % RING].state == s; k++) {}
        if (s < 0) continue;
        float x0 = at(&h, ring[i % RING].t, 0).x, x1 = at(&h, ring[(k < ring_n ? k : ring_n - 1) % RING].t, 0).x;
        if (pass == 0) {
            DrawRectangleRec((Rectangle){x0, h.y, x1 - x0, h.h}, SHADE[s]);
            DrawRectangleRec((Rectangle){x0, n.y, x1 - x0, n.h}, SHADE[s]);
        } else text(HIL_STATE_NAMES[s], x0 + 3, h.y + 3 + 15.0f * (labels++ % 3u), 15, MUTED);
    }
    for (int v = 0; v <= 1000; v += 200) {
        Vector2 p = at(&h, h.t0, v);
        DrawLineEx(p, (Vector2){AX1, p.y}, 1, LINE);
        text(TextFormat("%d", v), 24, p.y - 8, 15, MUTED);
    }
    for (int v = 0; v <= 6000; v += 2000) {
        Vector2 p = at(&n, n.t0, v);
        DrawLineEx(p, (Vector2){AX1, p.y}, 1, LINE);
        text(TextFormat("%d", v), 24, p.y - 8, 15, MUTED);
    }
    for (double t = ceil(h.t0 / 5.0) * 5.0; t <= t1; t += 5.0)
        text(TextFormat("%.0f s", t), at(&n, t, 0).x - 10, n.y + n.h + 4, 15, MUTED);
    const Color meas = {239, 138, 23, 255}, target = {31, 119, 180, 255}, cmd = {192, 57, 43, 255},
                rpm = {30, 132, 73, 255}, ref = {130, 130, 130, 255};
    curve(&h, from, 0, meas, 1.5f);
    curve(&h, from, 1, ref, 1.5f);
    curve(&h, from, 2, target, 2.0f);
    curve(&h, from, 3, BLACK, 2.2f);
    curve(&n, from, 4, cmd, 1.6f);
    curve(&n, from, 5, rpm, 2.0f);
    const struct {
        const char *s;
        Color c;
        float x, y;
    } L[] = {{"ball (simulated)", BLACK, 64, 46},       {"height sent by M2", meas, 215, 46},
             {"board's target", target, 380, 46},       {"reference", ref, 515, 46},
             {"blower target in M1 (rpm)", cmd, 64, 462}, {"blower speed (rpm)", rpm, 290, 462}};
    for (unsigned i = 0; i < sizeof L / sizeof L[0]; i++) {
        DrawRectangleRec((Rectangle){L[i].x, L[i].y + 7, 18, 3}, L[i].c);
        text(L[i].s, L[i].x + 24, L[i].y, 16, INK);
    }
    text("height (mm)", 760, 46, 16, MUTED);
}

/* ---- the right side */
static const struct {
    const char *name, *range;
} PARAMS[] = {{"kp", "0 - 200 rpm/mm"},          {"ki", "0 - 200 rpm/(mm s)"},     {"kd", "0 - 50 rpm s/mm"},
              {"hover_rpm", "500 - 6000 rpm"},   {"rate_rpm_s", "100 - 20000 rpm/s"}, {"n_min_rpm", "800 - 3000 rpm"},
              {"n_max_rpm", "1000 - 6000 rpm"},  {"abs_max_rpm", "read-only: must be refused"}};
#define N_PARAMS (sizeof PARAMS / sizeof PARAMS[0])
static double level = 500.0;
static bool wave, sw[HIL_SWITCHES], typing, dragging;
static unsigned param;
static char number[16] = "1.8";

static void set_level(double mm)
{
    level = mm < 100.0 ? 100.0 : mm > 850.0 ? 850.0 : mm;
    hil_run_level(&run, level);
}

static void send_param(void)
{
    char fields[80], *end;
    double v = strtod(number, &end);
    if (end == number || *end || !isfinite(v)) return;
    snprintf(fields, sizeof fields, "\"param\":\"%s\",\"value\":%g", PARAMS[param].name, v);
    hil_run_command(&run, "set", fields);
}

static void controls(bool live)
{
    float x = PX, y = 70;
    char mode[16] = "";
    if (run.op.have_status) hil_json_str(run.op.status, run.op.status_len, "mode", mode, sizeof mode);
    text("Operator (stands in for M5)", x, y - 26, 18, INK);
    if (button(x, y, 116, "Reset", (Color){246, 227, 180, 255}, live)) hil_run_command(&run, "reset", "");
    if (button(x + 126, y, 116, "Start", (Color){205, 236, 205, 255}, live) || (live && !typing && IsKeyPressed(KEY_G)))
        hil_run_command(&run, "start", "");
    if (button(x + 252, y, 116, "Stop", (Color){244, 204, 204, 255}, live) || (live && !typing && IsKeyPressed(KEY_S)))
        hil_run_command(&run, "stop", "");
    y += 44;
    static const char *const MODES[3] = {"hold", "wave", "game"};
    for (int i = 0; i < 3; i++)
        if (button(x + 126.0f * i, y, 116, MODES[i], !strcmp(mode, MODES[i]) ? ON : RAYWHITE, live)) {
            hil_run_command(&run, "mode", TextFormat("\"mode\":\"%s\"", MODES[i])); /* refused while flying */
            if (wave) hil_run_wave(&run, wave = false);
        }

    y += 58;
    bool m4 = live && run.m4_sends;
    text(args.no_m4 ? "Height: set by the M5 gateway (--no-m4)" : TextFormat("Height %.0f mm (stands in for M4)", level), x, y, 18, INK);
    Rectangle bar = {x, y + 30, 250, 8};
    float knob = x + 250.0f * (float)((level - 100.0) / 750.0);
    DrawRectangleRounded(bar, 1, 6, LINE);
    DrawCircleV((Vector2){knob, y + 34}, 10, m4 ? ACCENT : LINE);
    if (m4 && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
        CheckCollisionPointRec(GetMousePosition(), (Rectangle){x - 10, y + 20, 270, 28}))
        dragging = true;
    if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) dragging = false;
    if (dragging && m4) {
        double mm = round((100.0 + 750.0 * (GetMousePosition().x - x) / 250.0) / 10.0) * 10.0;
        if (mm != level) set_level(mm);
    }
    if (m4 && !typing && IsKeyPressed(KEY_UP)) set_level(level + 50.0);
    if (m4 && !typing && IsKeyPressed(KEY_DOWN)) set_level(level - 50.0);
    if (button(x + 268, y + 16, 100, wave ? "wave off" : "wave on", wave ? ON : RAYWHITE, m4))
        hil_run_wave(&run, wave = !wave);

    y += 68;
    text("Failures (simulated camera and M1)", x, y, 18, INK);
    y += 26;
    static const char *const SW[HIL_SWITCHES] = {"camera off", "only predicted", "fan_state off", "M1 fault", "E-stop"};
    for (int i = 0; i < HIL_SWITCHES; i++) {
        bool can = live && (i <= HIL_SW_BRIDGED || !args.real_m1);
        if (button(x + 126.0f * (i % 3), y + 40.0f * (i / 3), 116, SW[i], sw[i] ? BAD : RAYWHITE, can)) {
            sw[i] = !sw[i];
            if (i <= HIL_SW_BRIDGED) sw[1 - i] = false; /* one camera */
            if (i >= HIL_SW_M1_FAULT && !sw[i]) sw[HIL_SW_M1_FAULT] = sw[HIL_SW_ESTOP] = false;
            hil_run_switch(&run, (hil_switch_t)i, sw[i]);
        }
    }

    y += 94;
    text(TextFormat("Parameter: %s", PARAMS[param].range), x, y, 18, INK);
    y += 26;
    if (button(x, y, 136, PARAMS[param].name, RAYWHITE, live)) param = (param + 1u) % N_PARAMS;
    Rectangle box = {x + 146, y, 96, 34};
    DrawRectangleRounded(box, 0.2f, 6, WHITE);
    DrawRectangleRoundedLinesEx(box, 0.2f, 6, typing ? 2.0f : 1.0f, typing ? ACCENT : LINE);
    text(TextFormat("%s%s", number, typing && (int)(GetTime() * 2) % 2 ? "|" : ""), box.x + 8, y + 8, 18, INK);
    if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) typing = live && CheckCollisionPointRec(GetMousePosition(), box);
    size_t n = strlen(number);
    for (int c = GetCharPressed(); typing && c; c = GetCharPressed())
        if (((c >= '0' && c <= '9') || c == '.' || c == '-') && n + 1 < sizeof number) {
            number[n++] = (char)c;
            number[n] = '\0';
        }
    if (typing && n && (IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE))) number[n - 1] = '\0';
    if (button(x + 252, y, 116, "Set", RAYWHITE, live) || (typing && IsKeyPressed(KEY_ENTER))) send_param();
}

static void board_status(float y)
{
    static const char *const M1[5] = {"off", "armed", "run", "FAULT", "E-STOP"};
    const hil_op_t *op = &run.op;
    float x = PX;
    double h = 0, target = 0, n = 0, m1 = -1, lat = 0, lost = 0, stale = run.now - op->status_rx_s;
    if (!op->have_status) {
        text("Waiting for the board's status ...", x, y, 18, MUTED);
        return;
    }
    const char *s = op->status;
    size_t len = op->status_len;
    bool have_h = hil_json_num(s, len, "h_used_mm", &h), stuck = false;
    hil_json_num(s, len, "target_mm", &target);
    hil_json_num(s, len, "n_wanted_rpm", &n);
    hil_json_num(s, len, "m1_state", &m1);
    hil_json_num(s, len, "lat_max_us", &lat);
    hil_json_num(s, len, "heights_lost", &lost);
    hil_json_bool(s, len, "ball_stuck", &stuck);
    bool fault = !strcmp(op->state, "fault");
    DrawRectangleRounded((Rectangle){x, y, PW - 2, 34}, 0.2f, 6, fault ? BAD : !strcmp(op->state, "run") ? ON : SHADE[1]);
    text(TextFormat("%s%s%s", op->state, fault ? ": " : "", fault ? op->fault : ""), x + 12, y + 7, 20, INK);
    if (phase == P_RUNNING && stale > 0.5) text(TextFormat("no status for %.0f s", stale), x + 200, y + 8, 18, INK);
    y += 42;
    text(TextFormat("height %s mm   target %.0f mm   wanted %.0f rpm", have_h ? TextFormat("%.0f", h) : "-", target, n), x, y, 17, INK);
    text(TextFormat("M1 %s   stuck ball %s", m1 >= 0 && m1 < 5 ? M1[(int)m1] : "?", stuck ? "YES" : "no"), x, y + 21, 17, INK);
    if (args.board)
        text(TextFormat("worst latency %.2f ms   heights lost %.0f   restarts %u", lat / 1000.0, lost, run.link.restarts), x, y + 42, 17,
             lat > 5000.0 || lost > 0.0 || run.link.restarts ? RED : INK);
    y += 68;
    unsigned seen = op->n_acks_seen;
    for (unsigned i = 0; i < 3 && i < seen; i++) { /* the last answers, newest first */
        const hil_ack_t *k = &op->ack_log[(seen - 1u - i) % HIL_OP_ACK_LOG];
        char line[96];
        int m = snprintf(line, sizeof line, "%s%s%s: %s", k->cmd, k->param[0] ? " " : "", k->param, k->ok ? "ok" : k->reason);
        if (k->have_applied && m > 0 && (size_t)m < sizeof line) snprintf(line + m, sizeof line - (size_t)m, ", now %g", k->applied);
        text(line, x, y + 20.0f * i, 17, k->ok ? ACCENT : RED);
    }
    if (phase == P_RUNNING && run.is_manual && (fault || !strcmp(op->state, "idle")))
        text(fault ? "Clear the cause, then Reset, then Start." : "Ready: press Start.", x, y + 62, 17, MUTED);
}

static void choose(void)
{
    float x = 340;
    text("M3 control board", x, 150, 34, INK);
    text("Which board should fly the simulated ball?", x, 196, 20, MUTED);
    if (button(x, 250, 600, "Virtual board (no hardware)", ACCENT, true)) {
        args.board = args.real_m1 = false;
        start_run();
    }
    bool ports = args.cfg.height_port[0] != '\0';
    if (button(x, 300, 600, "ESP32, simulated M1 and blower", RAYWHITE, ports && args.cfg.m1_port[0])) {
        args.board = true;
        start_run();
    }
    if (button(x, 350, 600, "ESP32 with the real M1: the real blower turns!", BAD, ports)) {
        args.board = args.real_m1 = true;
        start_run();
    }
    text(ports ? TextFormat("Ports: board %s, M1 adapter %s (config/hil_config.json)", args.cfg.height_port,
                            args.cfg.m1_port[0] ? args.cfg.m1_port : "-")
               : "For the ESP32: copy config/hil_config.example.json to config/hil_config.json and set the ports.",
         x, 402, 17, MUTED);
}

static void load_font(void)
{
    static const char *const FILES[] = {"C:/Windows/Fonts/segoeui.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                                        "/usr/share/fonts/TTF/DejaVuSans.ttf"};
    font = GetFontDefault();
    for (unsigned i = 0; i < sizeof FILES / sizeof FILES[0]; i++)
        if (FileExists(FILES[i])) {
            font = LoadFontEx(FILES[i], 40, NULL, 0);
            break;
        }
    SetTextureFilter(font.texture, TEXTURE_FILTER_BILINEAR);
}

int main(int argc, char **argv)
{
    const char *av[64], *shot = NULL;
    double shot_at = 0.0;
    char err[256];
    int n = 0;
    bool scenario = false;
    for (int i = 1; i < argc && n < 60; i++) {
        if (!strcmp(argv[i], "--shot") && i + 2 < argc) {
            shot = argv[i + 1];
            shot_at = atof(argv[i + 2]);
            i += 2;
            continue;
        }
        scenario = scenario || !strcmp(argv[i], "--scenario");
        av[n++] = argv[i];
    }
    bool at_once = n > 0;
    if (!scenario) {
        av[n++] = "--scenario";
        av[n++] = "manual";
    }
    if (!hil_args_parse(&args, n, av, err, sizeof err)) {
        fprintf(stderr, "%s%susage: m3_panel [options] [--shot FILE.png SECONDS]\n%s", err, err[0] ? "\n" : "", HIL_OPTIONS_HELP);
        return 2;
    }
    level = args.target;
    if (!at_once) { /* for the choice in the window */
        hil_config_t cfg = args.cfg;
        if (hil_config_load(&cfg, "config/hil_config.json")) args.cfg = cfg;
    }

    SetTraceLogLevel(LOG_WARNING);
    SetConfigFlags(FLAG_MSAA_4X_HINT | FLAG_VSYNC_HINT);
    InitWindow(W, H, "M3 control board");
    SetTargetFPS(60);
    SetExitKey(KEY_NULL);
    load_font();
    if (at_once) start_run();
    double opened = GetTime();
    while (!WindowShouldClose()) {
        BeginDrawing();
        ClearBackground(PAPER);
        host_lock();
        if (phase == P_CHOOSE) {
            choose();
        } else if (phase == P_OPENING) {
            text(args.board ? "Looking for the board (up to 25 s) ..." : "Starting ...", 340, 300, 24, INK);
        } else if (phase == P_ERROR) {
            text("The board did not open:", 200, 260, 24, INK);
            text(error, 200, 300, 20, RED);
            if (!thread_on && button(200, 350, 140, "Back", RAYWHITE, true)) phase = P_CHOOSE;
        } else {
            const char *what = args.real_m1 ? "ESP32 and real M1" : args.board ? "ESP32" : "virtual board";
            text(TextFormat("M3 HIL, %s, %s   %.1f s%s", args.scenario, what, run.now, phase == P_ENDED ? "   ended" : ""),
                 AX0, 12, 24, INK);
            plots();
            bool manual = run.is_manual;
            if (manual) controls(phase == P_RUNNING);
            board_status(manual ? 482.0f : 70.0f);
            if (phase == P_ENDED && !manual)
                for (unsigned i = 0; i < run.n_checks && i < 22; i++)
                    text(TextFormat("%s  %.46s", run.checks[i].pass ? "ok" : "FAIL", run.checks[i].text), PX, 260 + 20.0f * i, 16,
                         run.checks[i].pass ? INK : RED);
        }
        host_unlock();
        EndDrawing();
        if (shot && GetTime() - opened >= shot_at) {
            Image im = LoadImageFromScreen();
            ExportImage(im, shot);
            UnloadImage(im);
            break;
        }
    }
    host_lock();
    quit_run = true;
    bool wait = thread_on;
    host_unlock();
    for (int i = 0; wait && i < 300; i++) { /* the run writes its files; a board search ends by itself */
        host_sleep_ms(10);
        host_lock();
        wait = thread_on;
        host_unlock();
    }
    if (phase == P_ENDED) printf("saved: %s.csv, .json, .svg\n", run.base);
    CloseWindow();
    return 0;
}
