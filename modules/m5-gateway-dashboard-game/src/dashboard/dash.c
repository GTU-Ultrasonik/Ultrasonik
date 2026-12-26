/* Ultrasonik dashboard core; see dash.h. Free-standing C99: no C library calls. */
#include "dash_internal.h"
#include "raster.h"

#include "uc_json.h"

#if defined(__GNUC__) || defined(__clang__)
#define D_FLOOR(x) __builtin_floor(x)
#define D_CEIL(x) __builtin_ceil(x)
#define D_ISNAN(x) __builtin_isnan(x)
#define D_NAN __builtin_nan("")
#else
#include <math.h>
#define D_FLOOR(x) floor(x)
#define D_CEIL(x) ceil(x)
#define D_ISNAN(x) isnan(x)
#define D_NAN NAN
#endif

/* ================================================================== small helpers */

static int seq(const char *a, const char *b)
{
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

static void scopy(char *d, size_t cap, const char *s)
{
    size_t k = 0;
    for (; s[k] && k + 1 < cap; k++) d[k] = s[k];
    d[k] = '\0';
}

static void zero(void *p, size_t n)
{
    volatile unsigned char *b = (volatile unsigned char *)p;
    while (n--) *b++ = 0;
}

static double dabs(double v) { return v < 0 ? -v : v; }
static double dmin(double a, double b) { return a < b ? a : b; }
static double dmax(double a, double b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }
/* text builder */
typedef struct {
    char *b;
    size_t cap, n;
} sb;
static void sb_init(sb *s, char *b, size_t cap)
{
    s->b = b;
    s->cap = cap;
    s->n = 0;
    b[0] = '\0';
}
static void sb_put(sb *s, const char *t)
{
    while (*t && s->n + 1 < s->cap) s->b[s->n++] = *t++;
    s->b[s->n] = '\0';
}
static void sb_putn(sb *s, const char *t, size_t n)
{
    for (size_t k = 0; k < n && s->n + 1 < s->cap; k++) s->b[s->n++] = t[k];
    s->b[s->n] = '\0';
}
static void sb_int(sb *s, long long v)
{
    char t[24];
    uj_fmt_i64(t, v);
    sb_put(s, t);
}
static void sb_fix(sb *s, double v, int dec)
{
    char t[40];
    uj_fmt_fixed(t, sizeof t, v, dec);
    sb_put(s, t);
}
static void sb_upper(sb *s, const char *t)
{
    while (*t && s->n + 1 < s->cap) {
        char c = *t++;
        s->b[s->n++] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
    }
    s->b[s->n] = '\0';
}

/* ================================================================== theme */

#define C_PANEL RS_HEX(0xFFFFFF)
#define C_FG RS_HEX(0x1D2330)
#define C_MUTED RS_HEX(0x667085)
#define C_LINE RS_HEX(0xE3E6EB)
#define C_GRID RS_HEX(0xECEEF2)
#define C_MARKER RS_HEX(0xC98A0B)
#define C_TARGET RS_HEX(0x6B7280)
#define C_FILT RS_HEX(0xB4234A)
#define C_RAW RS_HEX(0xE7A3B5)
#define C_MODEL RS_HEX(0x7C4DCC)
#define C_RPM RS_HEX(0xC05A12)
#define C_WANTED RS_HEX(0xE9A46C)
#define C_ERR RS_HEX(0x2462B8)

/* ================================================================== state */

static dash_model S;
const dash_model *dash_model_get(void) { return &S; }

static const char *const COL_NAMES[NCOL] = {"target_mm", "filt_mm", "raw_mm", "model_mm", "rpm", "wanted_rpm",
                                            "error_mm"};

/* ---- time series (ring buffer) ---- */
static double ser_x[MAX_ROWS];
static float ser_c[NCOL][MAX_ROWS];
static int ser_head, ser_n; /* oldest at (head - n) */
static double last_val[NCOL];
static double last_at_status, last_at_height, last_at_model;
static double mk_x[MAX_MARKERS];
static char mk_label[MAX_MARKERS][64];
static int mk_head, mk_n;

static int ring(int i) { return (ser_head - ser_n + i + MAX_ROWS) % MAX_ROWS; } /* i-th oldest */

static void series_add(double xs, const double row[NCOL])
{
    if (ser_n && xs <= ser_x[ring(ser_n - 1)]) return;
    ser_x[ser_head] = xs;
    for (int c = 0; c < NCOL; c++) ser_c[c][ser_head] = (float)row[c];
    ser_head = (ser_head + 1) % MAX_ROWS;
    if (ser_n < MAX_ROWS) ser_n++;
}

static void marker_add(double xs, const char *label)
{
    mk_x[mk_head] = xs;
    scopy(mk_label[mk_head], sizeof mk_label[0], label);
    mk_head = (mk_head + 1) % MAX_MARKERS;
    if (mk_n < MAX_MARKERS) mk_n++;
}

static int mk_idx(int i) { return (mk_head - mk_n + i + MAX_MARKERS) % MAX_MARKERS; }

/* index range of rows with x in [from, to] (binary search: rows are in time order) */
static void series_range(double from, double to, int *lo, int *hi)
{
    int a = 0, b = ser_n;
    while (a < b) {
        int m = (a + b) / 2;
        if (ser_x[ring(m)] < from) a = m + 1;
        else b = m;
    }
    *lo = a;
    a = *lo;
    b = ser_n;
    while (a < b) {
        int m = (a + b) / 2;
        if (ser_x[ring(m)] <= to) a = m + 1;
        else b = m;
    }
    *hi = a - 1;
}

static void stats(double from, double to, double *mean, double *osc)
{
    int lo, hi;
    series_range(from, to, &lo, &hi);
    double sum = 0, mn = 1e300, mx = -1e300;
    int n = 0;
    for (int i = lo; i <= hi; i++) {
        double e = ser_c[COL_ERR][ring(i)];
        if (D_ISNAN(e)) continue;
        sum += dabs(e);
        n++;
        mn = dmin(mn, e);
        mx = dmax(mx, e);
    }
    *mean = n ? sum / n : D_NAN;
    *osc = n ? (mx - mn) / 2 : D_NAN;
}

static void view_range(double *from, double *to)
{
    *to = ser_n ? ser_x[ring(ser_n - 1)] : 0;
    *from = *to - S.window_s;
}

/* ================================================================== activity, helpers */

static void activity(const char *text)
{
    for (int k = imin(S.nact, MAX_ACT - 1); k > 0; k--) scopy(S.act[k], sizeof S.act[0], S.act[k - 1]);
    scopy(S.act[0], sizeof S.act[0], text);
    S.activity_id++;
    if (S.nact < MAX_ACT) S.nact++;
}

static int is_controller(void) { return S.client && S.controller == S.client; }
static int can_command(void) { return S.conn == DASH_OPEN && is_controller() && !S.replay; }

static param_t *param_by_name(const char *name)
{
    for (int k = 0; k < S.nparams; k++)
        if (seq(S.params[k].name, name)) return &S.params[k];
    return 0;
}

/* value as shown to the operator (display unit and scale; digits from the step) */
static void shown(sb *s, const param_t *p, double v)
{
    if (D_ISNAN(v)) {
        sb_put(s, "\xe2\x80\x94");
        return;
    }
    double sc = p->scale, st = p->step * sc;
    int digits = 0;
    if (st < 1) {
        double t = st;
        while (t < 0.999999 && digits < 3) {
            t *= 10;
            digits++;
        }
    }
    sb_fix(s, v * sc, digits);
    const char *u = p->disp_unit[0] ? p->disp_unit : p->unit;
    if (u[0]) {
        sb_put(s, " ");
        sb_put(s, u);
    }
}

/* ================================================================== commands */

static void ws_send_obj(uj_w *w)
{
    int n = uj_w_finish(w);
    if (n > 0) host_ws_send(w->buf, (size_t)n);
}

static int send_cmd(const char *cmd, const char *param, double value, const char *mode)
{
    if (!can_command()) return 0;
    int req = S.req++;
    char buf[256];
    uj_w w;
    uj_w_init(&w, buf, sizeof buf);
    uj_w_obj(&w);
    uj_w_key(&w, "ws"); uj_w_str(&w, "cmd");
    uj_w_key(&w, "client_req"); uj_w_int(&w, req);
    uj_w_key(&w, "cmd"); uj_w_str(&w, cmd);
    if (param) {
        uj_w_key(&w, "param"); uj_w_str(&w, param);
        uj_w_key(&w, "value"); uj_w_num(&w, value);
    }
    if (mode) {
        uj_w_key(&w, "mode");
        uj_w_str(&w, mode);
    }
    uj_w_obj_end(&w);
    if (S.npending < MAX_PENDING) {
        pend_t *p = &S.pending[S.npending++];
        p->req = req;
        scopy(p->cmd, sizeof p->cmd, cmd);
        scopy(p->param, sizeof p->param, param ? param : "");
    }
    ws_send_obj(&w);
    return req;
}

static void set_badge(param_t *p, const char *kind, const char *text)
{
    scopy(p->badge, sizeof p->badge, kind);
    scopy(p->badge_text, sizeof p->badge_text, text ? text : kind);
}

static double snap(const param_t *p, double v)
{
    if (v < p->min) v = p->min;
    if (v > p->max) v = p->max;
    if (p->step > 0) v = p->min + D_FLOOR((v - p->min) / p->step + 0.5) * p->step;
    if (v > p->max) v = p->max;
    /* clean binary noise such as 0.30000000000000004 */
    double q = D_FLOOR(v * 1e9 + 0.5) / 1e9;
    return q;
}

static void send_set(param_t *p, double value)
{
    double v = snap(p, value); /* out-of-range values cannot be sent */
    if (!send_cmd("set", p->name, v, 0)) {
        p->slider = D_ISNAN(p->confirmed) ? p->def : p->confirmed;
        return;
    }
    p->slider = v;
    set_badge(p, "pending", "pending");
}

void dash_send_set(const char *name, double value)
{
    param_t *p = param_by_name(name);
    if (p) send_set(p, value);
}

/* Order that keeps every step consistent for the receiving module: the speed limits before the
 * hover speed (M3 refuses a hover speed outside them), the centre before the amplitudes (M4
 * refuses a wave that leaves the tube). */
static const char *const DEFAULTS_FIRST[3] = {"n_min_rpm", "n_max_rpm", "centre_mm"};

static int changed_from_default(int *list)
{
    int n = 0;
    for (int r = 0; r <= 3; r++) /* rank 0..2 first, then the rest in table order */
        for (int k = 0; k < S.nparams; k++) {
            param_t *p = &S.params[k];
            int rank = 3;
            for (int q = 0; q < 3; q++)
                if (seq(p->name, DEFAULTS_FIRST[q])) rank = q;
            if (rank != r) continue;
            if (D_ISNAN(p->confirmed) || dabs(p->confirmed - p->def) > 1e-9) list[n++] = k;
        }
    return n;
}

static void restore_defaults_start(double now)
{
    S.restore_n = changed_from_default(S.restore_list);
    S.restore_i = 0;
    S.restore_next = now;
    char t[80];
    sb s;
    sb_init(&s, t, sizeof t);
    sb_put(&s, "restoring ");
    sb_int(&s, S.restore_n);
    sb_put(&s, " default(s)");
    activity(t);
}

static void restore_defaults_step(double now)
{
    /* one after another, in the order above, 60 ms apart */
    while (S.restore_i < S.restore_n && now >= S.restore_next) {
        if (!can_command()) {
            S.restore_n = 0;
            return;
        }
        param_t *p = &S.params[S.restore_list[S.restore_i++]];
        p->slider = p->def;
        send_set(p, p->def);
        S.restore_next = now + 60.0;
    }
}

/* ================================================================== messages */

static uj_tok toks[8192];

static void str_of(const uj_doc *d, int t, char *out, size_t cap)
{
    if (!uj_is_str(d, t) || uj_str(d, t, out, cap) < 0) out[0] = '\0';
}

static double num_or_nan(const uj_doc *d, int t) { return uj_is_num(d, t) ? uj_num(d, t) : D_NAN; }

static void on_hello(const uj_doc *d)
{
    S.client = (int)uj_i64(d, uj_get(d, 0, "client"));
    int c = uj_get(d, 0, "controller");
    S.controller = uj_is_num(d, c) ? (int)uj_i64(d, c) : 0;
    S.hello_id++;
    S.simulation = uj_bool(d, uj_get(d, 0, "simulation"));
    S.zone_demo = uj_bool(d, uj_get(d, 0, "zone_demo"));
    S.replay = uj_bool(d, uj_get(d, 0, "replay"));
    str_of(d, uj_get(d, 0, "contract"), S.contract, sizeof S.contract);
    int ps = uj_get(d, 0, "parameters"), cur = uj_get(d, 0, "params");
    S.nparams = 0;
    for (int it = uj_first(d, ps); it >= 0 && S.nparams < MAX_PARAMS; it = uj_next_item(d, ps, it)) {
        param_t *p = &S.params[S.nparams++];
        zero(p, sizeof *p);
        str_of(d, uj_get(d, it, "name"), p->name, sizeof p->name);
        str_of(d, uj_get(d, it, "owner"), p->owner, sizeof p->owner);
        str_of(d, uj_get(d, it, "unit"), p->unit, sizeof p->unit);
        str_of(d, uj_get(d, it, "label"), p->label, sizeof p->label);
        int h = uj_get(d, it, "help");
        str_of(d, uj_get(d, h, "what"), p->what, sizeof p->what);
        str_of(d, uj_get(d, h, "up"), p->up, sizeof p->up);
        str_of(d, uj_get(d, h, "down"), p->down, sizeof p->down);
        int disp = uj_get(d, it, "display");
        p->scale = 1;
        if (disp >= 0) {
            str_of(d, uj_get(d, disp, "unit"), p->disp_unit, sizeof p->disp_unit);
            p->scale = uj_num(d, uj_get(d, disp, "scale"));
        }
        p->min = uj_num(d, uj_get(d, it, "min"));
        p->max = uj_num(d, uj_get(d, it, "max"));
        p->step = uj_num(d, uj_get(d, it, "step"));
        p->def = uj_num(d, uj_get(d, it, "default"));
        p->confirmed = num_or_nan(d, uj_get(d, cur, p->name));
        p->slider = D_ISNAN(p->confirmed) ? p->def : p->confirmed;
    }
    int ro = uj_get(d, 0, "read_only");
    S.nro = 0;
    for (int it = uj_first(d, ro); it >= 0 && S.nro < MAX_RO; it = uj_next_item(d, ro, it)) {
        str_of(d, uj_get(d, it, "name"), S.ro_name[S.nro], sizeof S.ro_name[0]);
        S.ro_value[S.nro++] = uj_num(d, uj_get(d, it, "value"));
    }
    int ms = uj_get(d, 0, "modes");
    S.nmodes = 0;
    for (int it = uj_first(d, ms); it >= 0 && S.nmodes < MAX_MODES; it = uj_next_item(d, ms, it))
        str_of(d, it, S.modes[S.nmodes++], sizeof S.modes[0]);
    char t[80];
    sb s;
    sb_init(&s, t, sizeof t);
    sb_put(&s, "connected as client ");
    sb_int(&s, S.client);
    sb_put(&s, " (contract ");
    sb_put(&s, S.contract);
    sb_put(&s, ")");
    activity(t);
}

static void on_data(const uj_doc *d, double now)
{
    if (S.last_data && now - S.last_data > 1500 && !S.replay) {
        ser_head = ser_n = mk_head = mk_n = 0;
        last_at_status = last_at_height = last_at_model = -1e18;
    }
    S.last_data = now;
    int items = uj_get(d, 0, "items");
    double rx = 0;
    int any = 0;
    for (int it = uj_first(d, items); it >= 0; it = uj_next_item(d, items, it)) {
        double t = uj_num(d, uj_get(d, it, "rx"));
        int m = uj_get(d, it, "msg");
        int ty = uj_get(d, m, "type");
        any = 1;
        if (t > rx) rx = t;
        if (uj_str_eq(d, ty, "height")) {
            S.seen[0] = now;
            last_at_height = t;
            last_val[COL_FILT] = uj_bool(d, uj_get(d, m, "filt_valid")) ? num_or_nan(d, uj_get(d, m, "filt_mm")) : D_NAN;
            last_val[COL_RAW] = uj_bool(d, uj_get(d, m, "raw_valid")) ? num_or_nan(d, uj_get(d, m, "raw_mm")) : D_NAN;
            int f = uj_get(d, m, "fps");
            S.have_fps = uj_is_num(d, f);
            S.fps = uj_num(d, f);
        } else if (uj_str_eq(d, ty, "status")) {
            S.seen[1] = now;
            last_at_status = t;
            last_val[COL_TARGET] = num_or_nan(d, uj_get(d, m, "target_mm"));
            last_val[COL_RPM] = num_or_nan(d, uj_get(d, m, "rpm"));
            last_val[COL_WANTED] = num_or_nan(d, uj_get(d, m, "n_wanted_rpm"));
            S.have_status = 1;
            str_of(d, uj_get(d, m, "state"), S.st_state, sizeof S.st_state);
            str_of(d, uj_get(d, m, "fault"), S.st_fault, sizeof S.st_fault);
            str_of(d, uj_get(d, m, "mode"), S.st_mode, sizeof S.st_mode);
            S.ball_stuck = uj_bool(d, uj_get(d, m, "ball_stuck"));
            int mf = uj_get(d, m, "m1_fault_code");
            S.have_m1_fault_code = uj_is_num(d, mf);
            S.m1_fault_code = (int)uj_i64(d, mf);
            int gz = uj_get(d, m, "game_zone");
            S.have_game_zone = uj_is_num(d, gz);
            S.game_zone = (int)uj_i64(d, gz);
            S.game_in_zone = uj_bool(d, uj_get(d, m, "game_in_zone"));
            S.game_phase = (int)uj_i64(d, uj_get(d, m, "game_phase"));
            S.game_score = (int)uj_i64(d, uj_get(d, m, "game_score"));
        } else if (uj_str_eq(d, ty, "model_height")) {
            S.seen[2] = now;
            last_at_model = t;
            last_val[COL_MODEL] = uj_bool(d, uj_get(d, m, "valid")) ? num_or_nan(d, uj_get(d, m, "h_mm")) : D_NAN;
        }
    }
    if (!any) return;
    /* a value older than 0.5 s is shown as a gap, never as a flat line */
    double row[NCOL];
    int st_old = last_at_status < rx - 500, h_old = last_at_height < rx - 500, m_old = last_at_model < rx - 500;
    row[COL_TARGET] = st_old ? D_NAN : last_val[COL_TARGET];
    row[COL_FILT] = h_old ? D_NAN : last_val[COL_FILT];
    row[COL_RAW] = h_old ? D_NAN : last_val[COL_RAW];
    row[COL_MODEL] = m_old ? D_NAN : last_val[COL_MODEL];
    row[COL_RPM] = st_old ? D_NAN : last_val[COL_RPM];
    row[COL_WANTED] = st_old ? D_NAN : last_val[COL_WANTED];
    row[COL_ERR] = (D_ISNAN(row[COL_TARGET]) || D_ISNAN(row[COL_FILT])) ? D_NAN : row[COL_TARGET] - row[COL_FILT];
    series_add(rx / 1000.0, row);
}

static void on_cmd_state(const uj_doc *d)
{
    char state[16], cmd[16], param[32], reason[48], mode[16];
    str_of(d, uj_get(d, 0, "state"), state, sizeof state);
    str_of(d, uj_get(d, 0, "cmd"), cmd, sizeof cmd);
    str_of(d, uj_get(d, 0, "param"), param, sizeof param);
    str_of(d, uj_get(d, 0, "reason"), reason, sizeof reason);
    str_of(d, uj_get(d, 0, "mode"), mode, sizeof mode);
    int ct = uj_get(d, 0, "client");
    int mine = ct < 0 || (int)uj_i64(d, ct) == S.client;
    param_t *p = param[0] ? param_by_name(param) : 0;
    if (seq(state, "pending")) {
        if (p && !mine) set_badge(p, "pending", "pending");
        return;
    }
    int req = (int)uj_i64(d, uj_get(d, 0, "client_req"));
    for (int k = 0; k < S.npending; k++)
        if (mine && S.pending[k].req == req) {
            S.pending[k] = S.pending[--S.npending];
            break;
        }
    if (seq(cmd, "mode") && seq(state, "confirmed") && mode[0]) scopy(S.mode, sizeof S.mode, mode);
    char t[120];
    sb s;
    sb_init(&s, t, sizeof t);
    if (seq(cmd, "set")) {
        sb_put(&s, param);
        sb_put(&s, " = ");
        size_t n;
        int vt = uj_get(d, 0, "value");
        if (vt >= 0) {
            const char *r = uj_raw(d, vt, &n);
            sb_putn(&s, r, n);
        }
    } else if (seq(cmd, "mode")) {
        sb_put(&s, "mode ");
        sb_put(&s, mode);
    } else {
        sb_put(&s, cmd);
    }
    sb_put(&s, ": ");
    sb_put(&s, state);
    if (reason[0] && !seq(reason, "ok")) {
        sb_put(&s, " (");
        sb_put(&s, reason);
        sb_put(&s, ")");
    }
    activity(t);
    if (!p) return;
    int at = uj_get(d, 0, "applied");
    if (seq(state, "confirmed")) {
        p->confirmed = uj_is_num(d, at) ? uj_num(d, at) : num_or_nan(d, uj_get(d, 0, "value"));
        set_badge(p, "", "");
    } else {
        /* refused or unconfirmed: back to the last confirmed value */
        if (seq(state, "refused") && uj_is_num(d, at)) p->confirmed = uj_num(d, at);
        char bt[48];
        sb b;
        sb_init(&b, bt, sizeof bt);
        if (seq(state, "refused")) {
            sb_put(&b, "refused: ");
            sb_put(&b, reason);
        } else {
            sb_put(&b, "unconfirmed");
        }
        set_badge(p, state, bt);
    }
    p->slider = D_ISNAN(p->confirmed) ? p->def : p->confirmed;
}

void dash_on_message(const char *json, size_t n, double now)
{
    uj_doc d;
    if (uj_parse(&d, json, n, toks, 8192) != UJ_OK || d.tok[0].type != UJ_OBJ) return;
    int kind = uj_get(&d, 0, "ws");
    if (uj_str_eq(&d, kind, "hello")) {
        on_hello(&d);
    } else if (uj_str_eq(&d, kind, "control")) {
        int c = uj_get(&d, 0, "controller");
        S.controller = uj_is_num(&d, c) ? (int)uj_i64(&d, c) : 0;
    } else if (uj_str_eq(&d, kind, "data")) {
        on_data(&d, now);
    } else if (uj_str_eq(&d, kind, "event")) {
        int m = uj_get(&d, 0, "msg");
        int ty = uj_get(&d, m, "type");
        if (uj_str_eq(&d, ty, "marker")) {
            char label[64], t[96];
            str_of(&d, uj_get(&d, m, "label"), label, sizeof label);
            marker_add(uj_num(&d, uj_get(&d, 0, "rx")) / 1000.0, label);
            sb s;
            sb_init(&s, t, sizeof t);
            sb_put(&s, "marker: ");
            sb_put(&s, label);
            activity(t);
        } else if (uj_str_eq(&d, ty, "health")) {
            int mods = uj_get(&d, m, "modules");
            static const char *const names[3] = {"m2", "m3", "m4"};
            for (int k = 0; k < 3; k++) S.online[k] = uj_bool(&d, uj_get(&d, uj_get(&d, mods, names[k]), "online"));
        }
    } else if (uj_str_eq(&d, kind, "cmd_state")) {
        on_cmd_state(&d);
    } else if (uj_str_eq(&d, kind, "error")) {
        char r[48], t[80];
        str_of(&d, uj_get(&d, 0, "reason"), r, sizeof r);
        if (!seq(r, "not_controller")) {
            sb s;
            sb_init(&s, t, sizeof t);
            sb_put(&s, "gateway: ");
            sb_put(&s, r);
            activity(t);
        }
    }
}

void dash_on_conn(int state, double now)
{
    S.conn = state;
    if (state != DASH_OPEN) {
        S.controller = 0;
        S.client = 0;
        S.dialog = S.restore_i = S.restore_n = S.npending = 0;
        S.have_status = S.have_fps = 0;
        for (int k = 0; k < 3; k++) S.seen[k] = S.online[k] = 0;
    }
    (void)now;
}

/* ================================================================== Studio actions */

static int starts(const char *s, const char *pre)
{
    while (*pre)
        if (*s++ != *pre++) return 0;
    return 1;
}

static void dash_export(int png);

static void click(const char *id, double now)
{
    if (seq(id, "b-control")) {
        char buf[64];
        uj_w w;
        uj_w_init(&w, buf, sizeof buf);
        uj_w_obj(&w);
        uj_w_key(&w, "ws"); uj_w_str(&w, "control");
        uj_w_key(&w, "action"); uj_w_str(&w, is_controller() ? "release" : "take");
        uj_w_obj_end(&w);
        ws_send_obj(&w);
    } else if (seq(id, "b-start")) send_cmd("start", 0, 0, 0);
    else if (seq(id, "b-stop")) send_cmd("stop", 0, 0, 0);
    else if (seq(id, "b-reset")) send_cmd("reset", 0, 0, 0);
    else if (seq(id, "b-recal")) send_cmd("recalibrate", 0, 0, 0);
    else if (seq(id, "b-defaults")) {
        int list[MAX_PARAMS];
        if (!changed_from_default(list)) activity("all parameters are already at their defaults");
        else S.dialog = 1;
    } else if (seq(id, "dlg-yes")) {
        S.dialog = 0;
        restore_defaults_start(now);
    } else if (seq(id, "dlg-no")) {
        S.dialog = 0;
    } else if (starts(id, "mode-")) {
        send_cmd("mode", 0, 0, id + 5);
    } else if (starts(id, "win-")) {
        long v = 0;
        for (const char *p = id + 4; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0');
        if (v > 0) S.window_s = (int)v;
    } else if (seq(id, "b-csv") || seq(id, "b-png")) {
        dash_export(seq(id, "b-png"));
    }
}

static const char *mode_help(const char *m)
{
    if (seq(m, "hold")) return "The ball is held at Centre (M4 sends a smooth step to it).";
    if (seq(m, "sine")) return "The ball follows a sine wave around Centre: Upper and Lower amplitude, Frequency.";
    if (seq(m, "asym")) return "Asymmetric wave: fast rise, slow fall. Rise-to-fall ratio sets the shape.";
    if (seq(m, "game"))
        return "Zone game: the player holds the ball in the lit zone with the game board's knob, which sets the "
               "bottom blower. Only from IDLE, not while the ball flies.";
    return m;
}

static const char *reset_cause(const char *f)
{
    if (seq(f, "power_up")) return "the control board has just started";
    if (seq(f, "no_height")) return "no new ball height for 200 ms (camera)";
    if (seq(f, "fan_state_lost")) return "no message from the blower controller (M1) for 100 ms";
    if (seq(f, "m1_fault")) return "the blower controller reported a fault";
    if (seq(f, "estop")) return "the emergency stop was pressed";
    if (seq(f, "launch_failed")) return "the ball did not lift within 1.5 s";
    return f;
}

static const char *const M1_FAULTS[8] = {"none", "link_lost", "no_speed_at_start", "speed_signal_lost",
                                         "estop", "power_up", "internal", "new_session"};

/* fills title / what / up / down for the element under the pointer */
static int help_for(const char *id, sb *title, sb *what, sb *up, sb *down)
{
    const char *s = S.have_status && S.st_state[0] ? S.st_state : "unknown";
    const char *ctrl = is_controller() ? "" : " You do not hold control now.";
    if (starts(id, "param-")) {
        param_t *p = param_by_name(id + 6);
        if (!p) return 0;
        sb_put(title, p->label);
        sb_put(what, p->what);
        sb_put(what, " Range ");
        shown(what, p, p->min);
        sb_put(what, " \xe2\x80\x93 ");
        shown(what, p, p->max);
        sb_put(what, ", default ");
        shown(what, p, p->def);
        sb_put(what, ". Owner: ");
        sb_upper(what, p->owner);
        sb_put(what, "; sent when the slider is released.");
        sb_put(up, p->up);
        sb_put(down, p->down);
        return 1;
    }
    if (starts(id, "mode-")) {
        sb_put(title, "Mode: ");
        sb_put(title, id + 5);
        sb_put(what, mode_help(id + 5));
        return 1;
    }
    if (seq(id, "b-control")) {
        sb_put(title, "Take / release control");
        sb_put(what, "Only one browser controls the rig; the others watch. Take control to change anything; "
                     "Release lets another browser take it. Disabled while another browser holds control, and in replay.");
    } else if (seq(id, "b-start")) {
        sb_put(title, "Start");
        sb_put(what, "Lifts the ball: the control board goes Launch, then Run. Enabled only in IDLE, with control. Now: ");
        sb_upper(what, s);
        sb_put(what, ".");
        sb_put(what, ctrl);
    } else if (seq(id, "b-stop")) {
        sb_put(title, "Stop");
        sb_put(what, "Stops the blowers: the ball drops onto the bottom grille and the control board returns to IDLE. "
                     "Enabled in LAUNCH or RUN. Now: ");
        sb_upper(what, s);
        sb_put(what, ".");
        sb_put(what, ctrl);
    } else if (seq(id, "b-reset")) {
        sb_put(title, "Reset");
        sb_put(what, "Leaves FAULT after a safety stop. Enabled only in FAULT, with control. The blower controller is "
                     "re-armed; then press Start to fly again. It does not change any parameter. ");
        if (seq(s, "fault")) {
            sb_put(what, "Now: FAULT because ");
            sb_put(what, S.st_fault[0] && !seq(S.st_fault, "none") ? reset_cause(S.st_fault) : "of a safety stop");
            if (seq(S.st_fault, "m1_fault") && S.have_m1_fault_code && S.m1_fault_code >= 0 && S.m1_fault_code < 8) {
                sb_put(what, " (");
                sb_put(what, M1_FAULTS[S.m1_fault_code]);
                sb_put(what, ")");
            }
            sb_put(what, ". Clear the cause, then press Reset.");
        } else {
            sb_put(what, "Now: ");
            sb_upper(what, s);
            sb_put(what, ", so Reset is not needed.");
        }
        sb_put(what, ctrl);
    } else if (seq(id, "b-defaults")) {
        int list[MAX_PARAMS];
        sb_put(title, "Restore defaults");
        sb_put(what, "Sets every live parameter that differs from its default back to the default from the contract (");
        sb_int(what, changed_from_default(list));
        sb_put(what, " now). Each change goes to its module and is confirmed and marked on the graphs, like a slider. "
                     "While the ball flies the controller's settings change too. This is not the Reset button: it does "
                     "not touch the rig's state or the safety limits.");
    } else if (seq(id, "b-recal")) {
        sb_put(title, "Recalibrate camera");
        sb_put(what, "The vision program (M2) finds the tube's calibration marks again, e.g. after the camera was "
                     "moved. Until then its heights are invalid.");
    } else if (seq(id, "b-csv")) {
        sb_put(title, "Export CSV");
        sb_put(what, "Saves the graphs' data in the visible window as a CSV file (one row per sample; markers at the end).");
    } else if (seq(id, "b-png")) {
        sb_put(title, "Export PNG");
        sb_put(what, "Saves the three graphs as one PNG image, with the time and the error figures.");
    } else if (starts(id, "win-")) {
        sb_put(title, "Window");
        sb_put(what, "Time span shown in the graphs. Mean error and oscillation are computed over this window.");
    } else if (seq(id, "stats")) {
        sb_put(title, "Error figures");
        sb_put(what, "Mean error: average distance between target and filtered height in the window. Oscillation: "
                     "half the peak-to-peak of that error (\xc2\xb1 value).");
    } else {
        return 0;
    }
    return 1;
}

/* ================================================================== PNG export: graph rendering */

static double nice_step(double range, int ticks)
{
    double raw = range / (ticks > 0 ? ticks : 1);
    double p = 1;
    while (p * 10 <= raw) p *= 10;
    while (p > raw) p /= 10;
    double m = raw / p;
    return (m < 1.5 ? 1 : m < 3 ? 2 : m < 7 ? 5 : 10) * p;
}

typedef struct {
    const char *label;
    int col;
    uint32_t color;
    int dashed;
    double scale; /* value shown = value * scale */
} line_t;

static double xs_buf[MAX_ROWS], ys_buf[MAX_ROWS];

static void chart(rs_canvas *c, int x, int y, int w, int h, const char *title, const char *unit, const line_t *lines,
                  int nl, double from, double to)
{
    rs_fill_rect(c, x, y, w, h, C_PANEL);
    rs_text(c, &font_bold, x + 8, y + 6, title, C_FG);
    /* legend with the latest values */
    int lx = x + 8 + rs_text_width(&font_bold, title) + 16;
    for (int k = 0; k < nl; k++) {
        if (lines[k].dashed) rs_hline_dashed(c, lx, lx + 16, y + 13, lines[k].color, 4, 3);
        else rs_fill_rect(c, lx, y + 12, 17, 2, lines[k].color);
        lx += 22;
        char t[64];
        sb s;
        sb_init(&s, t, sizeof t);
        sb_put(&s, lines[k].label);
        if (ser_n) {
            double v = ser_c[lines[k].col][ring(ser_n - 1)];
            sb_put(&s, " ");
            if (D_ISNAN(v)) sb_put(&s, "\xe2\x80\x94");
            else sb_fix(&s, v * lines[k].scale, lines[k].scale < 1 ? 1 : 0);
        }
        lx += rs_text(c, &font_small, lx, y + 7, t, C_MUTED) + 14;
    }
    int px = x + 56, py = y + 28, pw = w - 70, ph = h - 50;
    int lo, hi;
    series_range(from, to, &lo, &hi);
    double y0 = 1e300, y1 = -1e300;
    for (int k = 0; k < nl; k++)
        for (int i = lo; i <= hi; i++) {
            double v = ser_c[lines[k].col][ring(i)];
            if (D_ISNAN(v)) continue;
            v *= lines[k].scale;
            y0 = dmin(y0, v);
            y1 = dmax(y1, v);
        }
    if (y0 > y1) {
        y0 = 0;
        y1 = 1;
    }
    if (y1 - y0 < 1e-6) {
        y0 -= 1;
        y1 += 1;
    }
    double pad = (y1 - y0) * 0.08;
    y0 -= pad;
    y1 += pad;
    rs_axes ax = {from, to, y0, y1, px, py, pw, ph};
    /* grid and ticks */
    double ys = nice_step(y1 - y0, 4);
    for (double v = D_CEIL(y0 / ys) * ys; v <= y1; v += ys) {
        int yy = (int)rs_map_y(&ax, v);
        rs_hline(c, px, px + pw, yy, C_GRID);
        char t[32];
        sb s;
        sb_init(&s, t, sizeof t);
        sb_fix(&s, v, ys < 1 ? 1 : 0);
        rs_text_right(c, &font_small, px - 6, yy - 7, t, C_MUTED);
    }
    double xstep = nice_step(to - from, 6);
    for (double v = D_CEIL(from / xstep) * xstep; v <= to; v += xstep) {
        int xx = (int)rs_map_x(&ax, v);
        rs_vline(c, xx, py, py + ph, C_GRID);
        char t[32];
        sb s;
        sb_init(&s, t, sizeof t);
        sb_fix(&s, v, xstep < 1 ? 1 : 0);
        sb_put(&s, " s");
        rs_text_center(c, &font_small, xx, py + ph + 4, t, C_MUTED);
    }
    rs_text_up(c, &font_small, x + 6, py + ph / 2 + 10, unit, C_MUTED);
    rs_rect(c, px, py, pw + 1, ph + 1, C_LINE);
    /* series: copy the visible rows once, then draw (per-column spans when dense) */
    int n = hi >= lo ? hi - lo + 1 : 0;
    for (int i = 0; i < n; i++) xs_buf[i] = ser_x[ring(lo + i)];
    for (int k = 0; k < nl; k++) {
        for (int i = 0; i < n; i++) {
            double v = ser_c[lines[k].col][ring(lo + i)];
            ys_buf[i] = D_ISNAN(v) ? D_NAN : v * lines[k].scale;
        }
        rs_series(c, &ax, xs_buf, ys_buf, n, lines[k].color, 1.6, lines[k].dashed);
    }
    /* markers: dashed line, labels in up to 4 rows so they do not overlap */
    int rows_end[4] = {-100000, -100000, -100000, -100000};
    rs_clip(c, px, py, pw + 1, ph + 1);
    for (int i = 0; i < mk_n; i++) {
        int k = mk_idx(i);
        if (mk_x[k] < from || mk_x[k] > to) continue;
        int xx = (int)rs_map_x(&ax, mk_x[k]);
        rs_vline_dashed(c, xx, py, py + ph, C_MARKER, 5, 4);
        int tx = xx + 4, tw = rs_text_width(&font_small, mk_label[k]);
        int row = -1;
        for (int r = 0; r < 4; r++)
            if (rows_end[r] < tx) {
                row = r;
                break;
            }
        if (row < 0) row = 0;
        rows_end[row] = tx + tw + 6;
        rs_text(c, &font_small, tx, py + 2 + row * 13, mk_label[k], C_MARKER);
    }
    rs_noclip(c);
}

static const line_t L_HEIGHT[4] = {{"target", COL_TARGET, C_TARGET, 0, 0.1},
                                   {"filtered", COL_FILT, C_FILT, 0, 0.1},
                                   {"raw", COL_RAW, C_RAW, 0, 0.1},
                                   {"ghost ball (model)", COL_MODEL, C_MODEL, 1, 0.1}};
static const line_t L_SPEED[2] = {{"measured", COL_RPM, C_RPM, 0, 1}, {"wanted", COL_WANTED, C_WANTED, 1, 1}};
static const line_t L_ERR[1] = {{"error", COL_ERR, C_ERR, 0, 0.1}};

static void charts(rs_canvas *c, int x, int y, int w, int h, double from, double to)
{
    int h1 = h * 44 / 100, h2 = h * 28 / 100, h3 = h - h1 - h2;
    chart(c, x, y, w, h1, "Height", "cm", L_HEIGHT, 4, from, to);
    chart(c, x, y + h1, w, h2, "Bottom blower", "rpm", L_SPEED, 2, from, to);
    chart(c, x, y + h1 + h2, w, h3, "Error (target \xe2\x88\x92 filtered)", "cm", L_ERR, 1, from, to);
}

static void stats_text(sb *s, double from, double to)
{
    double mean, osc;
    stats(from, to, &mean, &osc);
    if (D_ISNAN(mean)) {
        sb_put(s, "mean error \xe2\x80\x94 \xc2\xb7 oscillation \xe2\x80\x94");
        return;
    }
    sb_put(s, "mean error ");
    sb_fix(s, mean / 10, 1);
    sb_put(s, " cm \xc2\xb7 oscillation \xc2\xb1");
    sb_fix(s, osc / 10, 1);
    sb_put(s, " cm");
}

static char export_buf[4 * 1024 * 1024];

static void dash_export(int png)
{
    char stamp[40], name[80];
    host_stamp(stamp, sizeof stamp);
    double from, to;
    view_range(&from, &to);
    sb nm;
    sb_init(&nm, name, sizeof name);
    sb_put(&nm, "ultrasonik_");
    sb_put(&nm, stamp);
    if (!png) {
        sb_put(&nm, ".csv");
        sb s;
        sb_init(&s, export_buf, sizeof export_buf);
        sb_put(&s, "rx_s");
        for (int k = 0; k < NCOL; k++) {
            sb_put(&s, ",");
            sb_put(&s, COL_NAMES[k]);
        }
        sb_put(&s, "\n");
        int lo, hi;
        series_range(from, to, &lo, &hi);
        for (int i = lo; i <= hi; i++) {
            int r = ring(i);
            sb_fix(&s, ser_x[r], 3);
            for (int k = 0; k < NCOL; k++) {
                sb_put(&s, ",");
                if (!D_ISNAN(ser_c[k][r])) sb_fix(&s, ser_c[k][r], 1);
            }
            sb_put(&s, "\n");
        }
        for (int i = 0; i < mk_n; i++) {
            int k = mk_idx(i);
            if (mk_x[k] < from || mk_x[k] > to) continue;
            sb_put(&s, "# marker,");
            sb_fix(&s, mk_x[k], 3);
            sb_put(&s, ",\"");
            for (const char *p = mk_label[k]; *p; p++) sb_putn(&s, *p == '"' ? "'" : p, 1);
            sb_put(&s, "\"\n");
        }
        host_download(name, export_buf, s.n, "text/csv");
        activity("CSV saved");
        return;
    }
    /* PNG: the three graphs, stacked, with the time and the error figures */
    sb_put(&nm, ".png");
    enum { PW = 1200, PH = 760 };
    static uint32_t px[PW * PH];
    rs_canvas pc;
    rs_init(&pc, px, PW, PH);
    rs_clear(&pc, C_PANEL);
    char cap[200];
    sb s;
    sb_init(&s, cap, sizeof cap);
    sb_put(&s, "Ultrasonik ");
    sb_put(&s, stamp);
    sb_put(&s, " \xe2\x80\x94 ");
    stats_text(&s, from, to);
    rs_text(&pc, &font_bold, 10, 8, cap, C_FG);
    charts(&pc, 0, 30, PW, PH - 30, from, to);
    size_t n = rs_png(&pc, (uint8_t *)export_buf, sizeof export_buf);
    if (n) {
        host_download(name, export_buf, n, "image/png");
        activity("PNG saved");
    }
}

/* ================================================================== init, tests */

int dash_help(const char *id, char *out, size_t cap)
{
    char tb[96], wb[900], ub[260], db[260];
    sb t, w, u, d, o;
    sb_init(&t, tb, sizeof tb);
    sb_init(&w, wb, sizeof wb);
    sb_init(&u, ub, sizeof ub);
    sb_init(&d, db, sizeof db);
    if (!help_for(id, &t, &w, &u, &d)) return 0;
    sb_init(&o, out, cap);
    sb_put(&o, tb);
    sb_put(&o, " | ");
    sb_put(&o, wb);
    sb_put(&o, " | ");
    sb_put(&o, ub);
    sb_put(&o, " | ");
    sb_put(&o, db);
    return 1;
}

void dash_init(void)
{
    zero(&S, sizeof S);
    S.req = 1;
    S.window_s = 10;
    scopy(S.mode, sizeof S.mode, "hold");
    ser_head = ser_n = 0;
    mk_head = mk_n = 0;
    for (int k = 0; k < NCOL; k++) last_val[k] = D_NAN;
    last_at_status = last_at_height = last_at_model = -1e18;
}

void dash_get_view(dash_view *v)
{
    v->conn = S.conn;
    v->client = S.client;
    v->controller = S.controller;
    v->replay = S.replay;
    scopy(v->state, sizeof v->state, S.st_state);
    scopy(v->mode, sizeof v->mode, S.st_mode);
    scopy(v->fault, sizeof v->fault, S.st_fault);
    v->n_params = S.nparams;
    v->n_rows = ser_n;
    v->n_markers = mk_n;
    v->pending = S.npending;
}

int dash_param(const char *name, double *confirmed, double *sliderv, const char **badge)
{
    param_t *p = param_by_name(name);
    if (!p) return 0;
    *confirmed = p->confirmed;
    *sliderv = p->slider;
    *badge = p->badge;
    return 1;
}

void dash_stats(double *mean, double *osc)
{
    double from, to;
    view_range(&from, &to);
    stats(from, to, mean, osc);
}

int dash_marker(int i, double *x_s, const char **label)
{
    if (i < 0 || i >= mk_n) return 0;
    int k = mk_idx(i);
    *x_s = mk_x[k];
    *label = mk_label[k];
    return 1;
}

int dash_row(int i, double *x_s, double cols[NCOL])
{
    if (i < 0 || i >= ser_n) return 0;
    int r = ring(i);
    *x_s = ser_x[r];
    for (int k = 0; k < NCOL; k++) cols[k] = ser_c[k][r];
    return 1;
}

int dash_action_enabled(const char *id)
{
    if (seq(id, "win-10") || seq(id, "win-30") || seq(id, "win-60") || seq(id, "win-300") ||
        seq(id, "b-csv") || seq(id, "b-png")) return 1;
    if (seq(id, "dlg-no")) return S.dialog;
    if (seq(id, "b-control"))
        return S.conn == DASH_OPEN && S.client && !S.replay && (!S.controller || is_controller());
    if (!can_command()) return 0;
    int flying = seq(S.st_state, "run") || seq(S.st_state, "launch");
    if (seq(id, "b-stop")) return flying;
    if (seq(id, "b-start")) return seq(S.st_state, "idle");
    if (seq(id, "b-reset")) return seq(S.st_state, "fault");
    if (seq(id, "dlg-yes")) return S.dialog;
    if (seq(id, "b-recal") || seq(id, "b-defaults")) return 1;
    if (starts(id, "mode-")) {
        if (flying && (seq(id + 5, "game") || seq(S.st_mode, "game"))) return 0;
        for (int i = 0; i < S.nmodes; i++)
            if (seq(id + 5, S.modes[i])) return 1;
    }
    return 0;
}

int dash_action(const char *id, double now)
{
    if (!dash_action_enabled(id)) return 0;
    click(id, now);
    return !seq(id, "b-defaults") || S.dialog;
}

int dash_tick(double now)
{
    restore_defaults_step(now);
    return S.restore_i < S.restore_n;
}

void dash_format_value(int index, double value, char *out, size_t cap)
{
    sb b;
    sb_init(&b, out, cap);
    if (index >= 0 && index < S.nparams) shown(&b, &S.params[index], value);
}
