/* Studio controls, telemetry status and LED indicators. */
#include "studio.h"

IMPORT(ui_clear) void ui_clear(const char *id);
IMPORT(ui_line) void ui_line(const char *id, const char *text);
IMPORT(ui_slider) void ui_slider(int i, const char *owner, const char *name, const char *label,
                                 double min, double max, double step, const char *help);
IMPORT(ui_value) void ui_value(int i, double v, double fill, const char *label,
                               const char *badge, const char *reason, int disabled);
IMPORT(ui_led) void ui_led(int strip, const char *color);
IMPORT(ui_dialog) void ui_dialog(const char *id, int show);
char *dash_wasm_inbuf(int n);

static unsigned last_hello, last_activity;
static int detailed, dragging = -1;
static const char *const modes[] = {"mode-hold", "mode-sine", "mode-asym", "mode-game"};
static const char *const windows[] = {"win-10", "win-30", "win-60", "win-300"};
static const int seconds[] = {10,30,60,300};
static const char *const modules[] = {"m2","m3","m4"};

static int fresh(const dash_model *m, int i, double now)
{
    return m->conn == DASH_OPEN && m->seen[i] > 0 && (m->replay || now - m->seen[i] < 1500);
}

static int live(const dash_model *m, double now)
{
    return fresh(m, 1, now) && m->client && m->controller == m->client && !m->replay;
}

static void make_controls(const dash_model *m)
{
    char help[1600], id[48] = "param-";
    ui_clear("params-m2");
    ui_clear("params-m3");
    ui_clear("params-m4");
    ui_clear("limits");
    for (int i = 0; i < m->nparams; ++i) {
        const param_t *p = &m->params[i];
        for (int k = 0; (id[6+k] = p->name[k]) != 0; ++k) {}
        if (!dash_help(id, help, sizeof help)) help[0] = 0;
        ui_slider(i, p->owner, p->name, p->label, p->min, p->max, p->step, help);
    }
    for (int i = 0; i < m->nro; ++i) {
        char text[96];
        int n = 0;
        while (m->ro_name[i][n]) { text[n] = m->ro_name[i][n]; n++; }
        text[n++] = ' '; text[n++] = '='; text[n++] = ' ';
        double v = m->ro_value[i];
        uj_fmt_fixed(text+n, sizeof text-n, v, v == __builtin_floor(v) ? 0 : 2);
        ui_line("limits", text);
    }
    for (int i = 0; i < 4; ++i)
        if (dash_help(modes[i], help, sizeof help)) ui_title(modes[i], help);
    dragging = -1;
}

static int locked(const param_t *p)
{
    return equal(p->badge, "pending") || equal(p->name, "obstacle_speed");
}

static void value(int i, double v, int disabled)
{
    const param_t *p = &dash_model_get()->params[i];
    char text[64];
    dash_format_value(i, v, text, sizeof text);
    const char *label = equal(p->name,"ff_enable") ? (v ? "On" : "Off") : text;
    double fill = p->max > p->min ? 100*(v-p->min)/(p->max-p->min) : 0;
    ui_value(i, v, fill, label, p->badge, p->badge_text, disabled);
}

EXPORT(studio_slider) void studio_slider(int i, double v, int commit, double now)
{
    const dash_model *m = dash_model_get();
    if (i < 0 || i >= m->nparams) return;
    const param_t *p = &m->params[i];
    dragging = -1;
    if (!live(m,now) || locked(p) || m->restore_i < m->restore_n || !__builtin_isfinite(v)) return;
    if (commit == 1) dash_send_set(p->name, v);
    if (!commit) dragging = i;
    value(i, dragging == i ? v : p->slider, locked(p));
}

static const char *run_action(const dash_model *m)
{
    if (equal(m->st_state,"fault")) return "b-reset";
    if (equal(m->st_state,"run") || equal(m->st_state,"launch")) return "b-stop";
    return "b-start";
}

EXPORT(studio_action) void studio_action(double now)
{
    const dash_model *m = dash_model_get();
    const char *id = dash_wasm_inbuf(1);
    if (equal(id, "details")) {
        detailed = !detailed;
        ui_pressed("details", detailed);
        ui_text("details", detailed ? "Hide extra series" : "Show all series");
        return;
    }
    int local = equal(id,"dlg-no") || equal(id,"b-control") || equal(id,"b-csv") || equal(id,"b-png");
    for (int i = 0; i < 4; ++i) local |= equal(id, windows[i]);
    if (!local && !live(m,now)) return;
    if (m->restore_i < m->restore_n && !local && !equal(id,"b-stop")) return;
    if ((equal(id,"b-start") || equal(id,"b-stop") || equal(id,"b-reset")) && !equal(id,run_action(m))) return;
    dash_action(id, now);
}

static void lights(const dash_model *m, int signal)
{
    static const char *const zones[] = {"Zone 1 · Target","Zone 2 · Target","Zone 3 · Target",
                                       "Zone 4 · Target","Zone 5 · Target","Zone 6 · Target"};
    static const char *const inside[] = {"Zone 1 · Inside","Zone 2 · Inside","Zone 3 · Inside",
                                        "Zone 4 · Inside","Zone 5 · Inside","Zone 6 · Inside"};
    int game = signal && equal(m->st_mode,"game");
    int z = m->game_zone, phase = game ? m->game_phase : -1;
    int active = phase == 2 && m->have_game_zone && z >= 0 && z < 6;
    ui_hidden("gameInfo", !game || !m->zone_demo);
    ui_hidden("points", !game);
    if (game) {
        char text[32];
        int n = uj_fmt_i64(text, m->game_score);
        text[n++]=' '; text[n++]='p'; text[n++]='t'; text[n++]='s'; text[n]=0;
        ui_text("points", text);
    }
    const char *label = !signal ? "No signal" : !game ? "Standby" :
        phase == 1 ? "Countdown" : phase == 3 ? "Paused" : phase == 4 ? "Round over" :
        active ? (m->game_in_zone ? inside[z] : zones[z]) : phase == 2 ? "No zone data" : "Waiting";
    ui_text("zone", label);
    for (int i = 0; i < 7; ++i) {
        int lit = active && (i == z || i == z+1);
        ui_led(i+1, lit ? (m->game_in_zone ? "#518dff" : "#30ed7d") :
               phase == 1 ? "#ff922c" : phase == 4 ? "#ff5459" : "");
    }
}

EXPORT(studio_init) void studio_init(void)
{
    dash_init();
    last_hello = last_activity = 0;
    dragging = -1;
    ui_clear("events");
}

EXPORT(studio_frame) void studio_frame(double now)
{
    const dash_model *m = dash_model_get();
    int up = m->conn == DASH_OPEN && m->client;
    int signal = fresh(m,1,now), ready = live(m,now);
    int restoring = dash_tick(now);
    if (last_hello != m->hello_id) {
        make_controls(m);
        last_hello = m->hello_id;
    }
    int owner = up && m->controller == m->client;
    ui_text("session", !up ? "Connecting" : m->replay ? "Replay" : m->simulation ? "Simulation" : "Live gateway");
    ui_class("network","online",up);
    ui_text("network", !up ? "Reconnecting" : m->replay ? "Replay" : "Gateway online");
    for (int i = 0; i < 3; ++i) ui_class(modules[i],"online",fresh(m,i,now));
    ui_text("control", owner ? "Release control" : m->controller ? "View only" : "Take control");
    ui_disabled("control", !dash_action_enabled("b-control") || restoring);
    char info[1600], text[96];
    text[0] = 0;
    if (fresh(m,0,now) && m->have_fps) {
        uj_fmt_fixed(text,sizeof text,m->fps,0);
        int n=0;
        while (text[n]) ++n;
        text[n++]=' '; text[n++]='f'; text[n++]='p'; text[n++]='s'; text[n]=0;
    }
    ui_text("fps",text);
    const char *action = run_action(m);
    int reset = equal(action,"b-reset"), stop = equal(action,"b-stop");
    ui_class("run","reset",reset);
    ui_class("run","stop",stop);
    ui_hidden("icon-reset",!reset);
    ui_hidden("icon-stop",!stop);
    ui_hidden("icon-start",reset || stop);
    ui_text("run-label",reset ? "Reset" : stop ? "Stop" : "Start");
    ui_disabled("run", !ready || !dash_action_enabled(action));
    if (dash_help(action,info,sizeof info)) ui_title("run",info);
    const char *state = !signal ? "No signal" : m->ball_stuck ? "Ball stuck" :
        reset ? "Fault" : equal(m->st_state,"launch") ? "Launching" : stop ? "Running" : "Idle";
    if (reset && signal) {
        int n=0;
        const char *prefix="Fault · ";
        while (*prefix) text[n++]=*prefix++;
        for (int i=0;m->st_fault[i];i++) text[n++]=m->st_fault[i]=='_' ? ' ' : m->st_fault[i];
        text[n]=0;
        state=text;
    }
    ui_text("state",state);
    ui_class("state","warn",!signal || reset || m->ball_stuck);
    const char *mode = equal(m->st_mode,"wave") ? m->mode : m->st_mode;
    for (int i = 0; i < 4; ++i) {
        ui_pressed(modes[i],signal && equal(mode,modes[i]+5));
        ui_disabled(modes[i],!ready || restoring || !dash_action_enabled(modes[i]));
        ui_pressed(windows[i],m->window_s == seconds[i]);
    }
    ui_disabled("restore",!ready || restoring);
    ui_disabled("recal",!ready || restoring);
    ui_disabled("apply",!ready || restoring);
    ui_dialog("confirm",m->dialog);
    if (!ready) dragging = -1;
    for (int i = 0; i < m->nparams; ++i) {
        const param_t *p = &m->params[i];
        if (dragging != i) value(i,p->slider,!ready || restoring || locked(p));
    }
    lights(m,signal);
    if (last_activity != m->activity_id) {
        ui_clear("events");
        for (int i=0; i<m->nact; ++i) ui_line("events",m->act[i]);
        last_activity = m->activity_id;
    }
    ui_text("notice",!up ? "Gateway disconnected" : m->nact ? m->act[0] : "Connected to gateway");
    studio_plots(up && detailed, up && (m->replay || now - m->last_data < 1500));
}

EXPORT(studio_run) const char *studio_run(void) { return run_action(dash_model_get()); }
