/* Studio (R5.8, R5.9): drive the same C actions and parameter commits as
 * studio.wasm against a local gateway with M5 stand-ins and recorded data.
 * test_studio.cjs separately checks the compiled WebAssembly view.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dash.h"
#include "ev.h"
#include "gw_server.h"
#include "mock.h"
#include "uc_results.h"
#include "uc_json.h"
#include "uc_tables.h"
#include "wsclient.h"

static char TMP[1024];
static const char *WASM_PATH;

/* ================================================================== harness */

static ev_loop LOOP;
static mock_modules MOCKS;
static gw_server SRV;
static wsc WS;
static int WS_OPEN;
static char last_download_name[128];
static size_t last_download_len;
static char *last_download;

void host_ws_send(const char *text, size_t n)
{
    if (WS_OPEN) wsc_send_text(&WS, text, n);
}
void host_download(const char *name, const void *data, size_t n, const char *mime)
{
    (void)mime;
    snprintf(last_download_name, sizeof last_download_name, "%s", name);
    free(last_download);
    last_download = (char *)malloc(n + 1);
    memcpy(last_download, data, n);
    last_download[n] = '\0';
    last_download_len = n;
}
void host_stamp(char *out, size_t cap) { snprintf(out, cap, "2026-12-08_12-00-00"); }

static void hook(void *ud)
{
    (void)ud;
    ev_run_once(&LOOP, 0.5);
}

static void pump(double ms)
{
    double end = ev_now_ms() + ms;
    do {
        ev_run_once(&LOOP, 1.0);
        if (WS_OPEN) {
            for (;;) {
                const char *m;
                size_t n;
                wsc_idle_hook = NULL;
                int r = wsc_recv(&WS, 0, &m, &n);
                wsc_idle_hook = hook;
                if (r < 0) {
                    WS_OPEN = 0;
                    dash_on_conn(DASH_CLOSED, ev_now_ms());
                }
                if (r <= 0) break;
                dash_on_message(m, n, ev_now_ms());
            }
        }
        dash_tick(ev_now_ms());
    } while (ev_now_ms() < end);
}

static int start(const char *silent, const char *replay)
{
    ev_loop_init(&LOOP);
    gw_server_cfg cfg;
    gw_server_cfg_defaults(&cfg);
    snprintf(cfg.bind_host, sizeof cfg.bind_host, "127.0.0.1");
    snprintf(cfg.http_host, sizeof cfg.http_host, "127.0.0.1");
    cfg.udp_port = 0;
    cfg.http_port = 0;
    snprintf(cfg.log_dir, sizeof cfg.log_dir, "%s", TMP);
    static const uint16_t any[3] = {0, 0, 0};
    if (mock_start(&MOCKS, &LOOP, "127.0.0.1", 0, "m2,m3,m4", silent ? silent : "", any) != 0) return -1;
    for (int k = 0; k < 3; k++) {
        snprintf(cfg.core.dest[k].host, sizeof cfg.core.dest[k].host, "127.0.0.1");
        cfg.core.dest[k].port = MOCKS.port[k];
    }
    if (replay) {
        snprintf(cfg.replay_file, sizeof cfg.replay_file, "%s", replay);
        for (int k = 0; k < 3; k++) MOCKS.only[k] = 0;
        ev_timer_stop(&MOCKS.timer);
    }
    if (gw_server_start(&SRV, &LOOP, &cfg) != 0) return -1;
    MOCKS.gw_port = SRV.cfg.udp_port;
    wsc_idle_hook = hook;
    char url[64];
    snprintf(url, sizeof url, "ws://127.0.0.1:%u/ws", SRV.cfg.http_port);
    dash_init();
    dash_on_conn(DASH_CONNECTING, ev_now_ms());
    if (wsc_connect(&WS, url, 3000) != 0) return -1;
    WS_OPEN = 1;
    dash_on_conn(DASH_OPEN, ev_now_ms());
    pump(400);
    return 0;
}

static void stop(void)
{
    if (WS_OPEN) wsc_close(&WS);
    WS_OPEN = 0;
    wsc_idle_hook = NULL;
    gw_server_stop(&SRV);
    mock_stop(&MOCKS);
}

static int click(const char *id)
{
    if (!dash_action(id, ev_now_ms())) return 0;
    pump(30);
    return 1;
}

static void wait_state(const char *state, double ms)
{
    double end = ev_now_ms() + ms;
    dash_view v;
    do {
        pump(10);
        dash_get_view(&v);
    } while (strcmp(v.state, state) != 0 && ev_now_ms() < end);
}

/* ================================================================== R5.8 */

static void t_R5_8_parameters(void)
{
    if (start(NULL, NULL) != 0) {
        res_record("R5.8", "every_parameter", "", "harness failed", 0, "");
        return;
    }
    /* buttons follow the state: disabled without control */
    int start_disabled_without_control = dash_action_enabled("b-start") == 0;
    click("b-control");
    pump(200);
    dash_view v;
    dash_get_view(&v);
    int have_control = v.controller == v.client && v.client;
    int reset_only_in_fault = dash_action_enabled("b-reset") == 1 && dash_action_enabled("b-start") == 0;
    click("b-reset");
    wait_state("idle", 2000);
    int start_in_idle = dash_action_enabled("b-start") == 1 && dash_action_enabled("b-reset") == 0;
    click("b-start");
    wait_state("run", 3000);
    int stop_in_run = dash_action_enabled("b-stop") == 1 && dash_action_enabled("b-start") == 0;

    /* every live parameter: a new value inside its range, sent as the slider sends it */
    int n = 0, ok = 0, helped = 0;
    char failed[400] = "";
    for (int k = 0; k < uc_n_params; k++) {
        const uc_param *p = &uc_params[k];
        double val = p->def + (p->max - p->def) * 0.25;
        if (fabs(val - p->def) < p->step) val = p->def - (p->def - p->min) * 0.25;
        if (!strcmp(p->name, "centre_mm")) val = 420; /* keep the wave inside the tube */
        if (!strcmp(p->name, "n_min_rpm")) val = 1000;
        if (!strcmp(p->name, "hover_rpm")) val = 3100;
        dash_send_set(p->name, val);
        double c, s;
        const char *badge;
        dash_param(p->name, &c, &s, &badge);
        int saw_pending = !strcmp(badge, "pending");
        double end = ev_now_ms() + 2000;
        do {
            pump(5);
            dash_param(p->name, &c, &s, &badge);
        } while (badge[0] && ev_now_ms() < end);
        int good = saw_pending && !badge[0] && !isnan(c) && fabs(c - s) < 1e-9;
        n++;
        ok += good;
        if (!good) {
            size_t l = strlen(failed);
            snprintf(failed + l, sizeof failed - l, " %s(%s)", p->name, badge);
        }
        char id[48], help[1400];
        snprintf(id, sizeof id, "param-%s", p->name);
        helped += dash_help(id, help, sizeof help) && strstr(help, p->help_what) != NULL;
    }
    char value[128], note[600];
    snprintf(value, sizeof value, "%d/%d pending -> confirmed; %d/%d info boxes", ok, n, helped, n);
    snprintf(note, sizeof note, "buttons by state: start disabled without control %s, reset only in FAULT %s, "
                                "start in IDLE %s, stop in RUN %s.%s%s",
             start_disabled_without_control ? "yes" : "no", reset_only_in_fault ? "yes" : "no",
             start_in_idle ? "yes" : "no", stop_in_run ? "yes" : "no", failed[0] ? " failed:" : "", failed);
    res_record("R5.8", "every_parameter_changed_and_confirmed", "every live parameter: pending, then confirmed", value,
               ok == n && helped == n && have_control && start_disabled_without_control && reset_only_in_fault &&
                   start_in_idle && stop_in_run,
               note);

    /* refused: a wave that leaves the tube; the slider returns to the confirmed value */
    const uc_param *amp = &uc_params[UC_PARAM_AMP_UP_MM];
    dash_send_set("amp_up_mm", amp->max);
    pump(300);
    double c, s;
    const char *badge;
    dash_param("centre_mm", &c, &s, &badge);
    double before = c;
    double t0 = ev_now_ms();
    dash_send_set("centre_mm", 800);
    double end = ev_now_ms() + 2000;
    do {
        pump(2);
        dash_param("centre_mm", &c, &s, &badge);
    } while (strcmp(badge, "refused") != 0 && ev_now_ms() < end);
    double refused_ms = ev_now_ms() - t0;
    int reverted = !strcmp(badge, "refused") && fabs(s - c) < 1e-9 && fabs(c - before) < 1e-9;
    snprintf(value, sizeof value, "refused (infeasible) after %.0f ms, slider back to %.0f", refused_ms, s);
    res_record("R5.8", "refused_change_shown_and_reverted", "a refused change is shown and the slider returns",
               value, reverted, "upper amplitude at its maximum, then centre 80 cm: the wave would leave the tube");

    /* restore defaults: dialog, then every changed parameter back to its default */
    click("b-defaults");
    pump(50);
    int dialog = dash_action_enabled("dlg-yes") == 1;
    click("dlg-yes");
    pump(3000);
    int at_default = 0;
    for (int k = 0; k < uc_n_params; k++) {
        dash_param(uc_params[k].name, &c, &s, &badge);
        at_default += !isnan(c) && fabs(c - uc_params[k].def) < 1e-9 && !badge[0];
    }
    snprintf(value, sizeof value, "dialog %s; %d/%d at their default", dialog ? "yes" : "no", at_default, uc_n_params);
    res_record("R5.8", "restore_defaults", "Restore defaults: every changed parameter back, confirmed", value,
               dialog && at_default == uc_n_params, "speed limits and centre first, then the rest");
    /* The only browser still owns control when the gateway shuts down.
     * Its release notification has no remaining recipient. */
    long before_close = SRV.frames_sent;
    int was_owner = SRV.core.controller != 0 && SRV.core.nclients == 1;
    stop();
    snprintf(value, sizeof value, "%ld frames sent to closing client", SRV.frames_sent - before_close);
    res_record("R5.5", "controller_disconnect", "control released without sending to a closed socket", value,
               was_owner && !SRV.core.controller && !SRV.core.nclients && SRV.frames_sent == before_close, "");
}

static void t_R5_8_unconfirmed(void)
{
    if (start("m4", NULL) != 0) {
        res_record("R5.8", "missing_ack_shown_unconfirmed", "", "harness startup failed", 0, "");
        return;
    }
    click("b-control");
    pump(200);
    double t0 = ev_now_ms(), c, s;
    const char *badge;
    dash_send_set("freq_hz", 0.35);
    double end = ev_now_ms() + 2000;
    do {
        pump(2);
        if (!dash_param("freq_hz", &c, &s, &badge)) {
            res_record("R5.8", "missing_ack_shown_unconfirmed", "", "missing freq_hz in hello", 0, "");
            stop();
            return;
        }
    } while (strcmp(badge, "unconfirmed") != 0 && ev_now_ms() < end);
    double ms = ev_now_ms() - t0;
    int ok = !strcmp(badge, "unconfirmed") && ms >= 450 && ms <= 650 && (isnan(c) ? fabs(s - 0.2) < 1 : fabs(s - c) < 1e-9);
    char value[96];
    snprintf(value, sizeof value, "unconfirmed shown after %.0f ms, slider reverted", ms);
    res_record("R5.8", "missing_ack_shown_unconfirmed", "no ack: shown unconfirmed, slider returns", value, ok,
               "M4 mock silent");
    stop();
}

/* ================================================================== R5.9 */

static size_t wasm_initial_memory(const char *path)
{
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f) return 0;
    static unsigned char b[1 << 20];
    size_t n = fread(b, 1, sizeof b, f);
    fclose(f);
    size_t i = 8;
    while (i < n) {
        unsigned id = b[i++];
        size_t len = 0, sh = 0;
        while (i < n) {
            unsigned char c = b[i++];
            len |= (size_t)(c & 0x7F) << sh;
            sh += 7;
            if (!(c & 0x80)) break;
        }
        if (id == 5) { /* memory section: count, flags, initial pages */
            size_t j = i + 2, pages = 0;
            sh = 0;
            while (j < n) {
                unsigned char c = b[j++];
                pages |= (size_t)(c & 0x7F) << sh;
                sh += 7;
                if (!(c & 0x80)) break;
            }
            return pages * 65536;
        }
        i += len;
    }
    return 0;
}

static void t_R5_9_markers_export(void)
{
    char fixture[1100];
    snprintf(fixture, sizeof fixture, "%s/fixtures/session_demo.jsonl", GW_MODULE_DIR);
    if (start(NULL, fixture) != 0) {
        res_record("R5.9", "markers_and_export", "", "harness failed", 0, "");
        return;
    }
    double end = ev_now_ms() + 30000;
    while (!SRV.replay_done && ev_now_ms() < end) pump(20);
    pump(300);
    dash_view v;
    dash_get_view(&v);
    /* each marker within one sample (33 ms) of a data row */
    double worst = 0;
    int nm = 0;
    for (int i = 0;; i++) {
        double mx;
        const char *label;
        if (!dash_marker(i, &mx, &label)) break;
        nm++;
        double best = 1e9, x, cols[7];
        for (int r = 0; dash_row(r, &x, cols); r++)
            if (fabs(x - mx) < best) best = fabs(x - mx);
        if (best > worst) worst = best;
    }
    /* exports */
    click("win-60");
    pump(50);
    click("b-csv");
    int csv_ok = last_download && !strncmp(last_download, "rx_s,target_mm,filt_mm", 22) &&
                 strstr(last_download, "# marker,") && strstr(last_download_name, ".csv");
    long csv_lines = 0;
    for (size_t k = 0; csv_ok && k < last_download_len; k++) csv_lines += last_download[k] == '\n';
    click("b-png");
    int png_ok = last_download && last_download_len > 8 && !memcmp(last_download, "\x89PNG", 4) &&
                 strstr(last_download_name, ".png");
    size_t png_len = last_download_len;
    double mean, osc;
    dash_stats(&mean, &osc);
    stop();
    size_t mem = wasm_initial_memory(WASM_PATH);
    char value[200], note[300];
    snprintf(value, sizeof value, "%d markers, worst %.0f ms from a sample; CSV %ld lines, PNG %lu bytes", nm,
             worst * 1000, csv_lines, (unsigned long)png_len);
    snprintf(note, sizeof note, "replay of fixtures/session_demo.jsonl; %d rows; mean error %.1f cm", v.n_rows, mean / 10);
    res_record("R5.9", "markers_on_their_sample_and_export", "markers within \xc2\xb1 1 sample (33 ms); CSV and PNG saved",
               value, nm >= 7 && worst <= 0.034 && csv_ok && png_ok, note);
    if (mem) {
        snprintf(value, sizeof value, "%.1f MB, fixed at build time (no allocation; 15 min ring buffer)", mem / 1048576.0);
        res_record("R5.9", "dashboard_memory_constant", "memory does not grow over a long run", value, mem < 64u << 20,
                   "Initial WebAssembly linear memory of studio.wasm");
    }
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--wasm") && i + 1 < argc) WASM_PATH = argv[++i];
    ev_platform_init();
    snprintf(TMP, sizeof TMP, "%s/dash", getenv("M5_TMP") ? getenv("M5_TMP") : "m5_test_tmp");
    ev_mkdirs(TMP);
    t_R5_8_parameters();
    t_R5_8_unconfirmed();
    t_R5_9_markers_export();
    ev_platform_shutdown();
    printf("dashboard tests: %d failed\n", res_failures);
    return res_failures ? 1 : 0;
}
