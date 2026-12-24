/*
 * Records fixtures/session_demo.jsonl: a session with the mock modules and known parameter
 * changes at known times. Used by the replay, marker and trace tests.
 *
 *   record_demo_session [--out fixtures/session_demo.jsonl] [--seconds 24]
 *
 * Script (seconds after start): 0.5 take control, 1 reset, 1.5 start, 6 target_mm
 * 500 -> 300 (hold), 11 mode sine, 13 freq_hz 0.4, 17 amp_up_mm 100, 21 stop.
 * The gateway, the mocks and the scripted browser run in one event loop; the browser talks
 * to the gateway core directly, exactly as its WebSocket messages would.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ev.h"
#include "gw_server.h"
#include "mock.h"

static const struct {
    double at;
    const char *json;
} SCRIPT[] = {
    {0.5, "{\"ws\":\"control\",\"action\":\"take\"}"},
    {1.0, "{\"ws\":\"cmd\",\"client_req\":0,\"cmd\":\"reset\"}"},
    {1.5, "{\"ws\":\"cmd\",\"client_req\":1,\"cmd\":\"start\"}"},
    {6.0, "{\"ws\":\"cmd\",\"client_req\":2,\"cmd\":\"set\",\"param\":\"target_mm\",\"value\":300}"},
    {11.0, "{\"ws\":\"cmd\",\"client_req\":3,\"cmd\":\"mode\",\"mode\":\"sine\"}"},
    {13.0, "{\"ws\":\"cmd\",\"client_req\":4,\"cmd\":\"set\",\"param\":\"freq_hz\",\"value\":0.4}"},
    {17.0, "{\"ws\":\"cmd\",\"client_req\":5,\"cmd\":\"set\",\"param\":\"amp_up_mm\",\"value\":100}"},
    {21.0, "{\"ws\":\"cmd\",\"client_req\":6,\"cmd\":\"stop\"}"},
};

int main(int argc, char **argv)
{
    char out[1024];
    snprintf(out, sizeof out, "%s/fixtures/session_demo.jsonl", GW_MODULE_DIR);
    double seconds = 24.0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--out") && i + 1 < argc) snprintf(out, sizeof out, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
        else {
            printf("usage: record_demo_session [--out FILE] [--seconds S]\n");
            return 2;
        }
    }
    ev_platform_init();
    static ev_loop loop;
    static mock_modules mocks;
    static gw_server srv;
    ev_loop_init(&loop);
    static const uint16_t any[3] = {0, 0, 0};
    if (mock_start(&mocks, &loop, "127.0.0.1", 0, "m2,m3,m4", "", any) != 0) return 1;
    gw_server_cfg cfg;
    gw_server_cfg_defaults(&cfg);
    snprintf(cfg.bind_host, sizeof cfg.bind_host, "127.0.0.1");
    snprintf(cfg.http_host, sizeof cfg.http_host, "127.0.0.1");
    cfg.udp_port = 0;
    cfg.http_port = 0;
    char tmpdir[1100];
    snprintf(tmpdir, sizeof tmpdir, "%s.tmp", out);
    snprintf(cfg.log_dir, sizeof cfg.log_dir, "%s", tmpdir);
    for (int k = 0; k < 3; k++) {
        snprintf(cfg.core.dest[k].host, sizeof cfg.core.dest[k].host, "127.0.0.1");
        cfg.core.dest[k].port = mocks.port[k];
    }
    if (gw_server_start(&srv, &loop, &cfg) != 0) return 1;
    mocks.gw_port = srv.cfg.udp_port;
    int cid = gw_connect(&srv.core);
    double t0 = ev_now_ms();
    size_t next = 0;
    while (ev_now_ms() - t0 < seconds * 1000.0 && !ev_stop_requested()) {
        double now_s = (ev_now_ms() - t0) / 1000.0;
        while (next < sizeof SCRIPT / sizeof SCRIPT[0] && SCRIPT[next].at <= now_s) {
            gw_on_client(&srv.core, cid, SCRIPT[next].json, strlen(SCRIPT[next].json));
            next++;
        }
        double wait = next < sizeof SCRIPT / sizeof SCRIPT[0] ? (SCRIPT[next].at - now_s) * 1000.0 : 100.0;
        ev_run_once(&loop, wait < 100.0 ? wait : 100.0);
    }
    char logpath[1024];
    snprintf(logpath, sizeof logpath, "%s", srv.log.path);
    gw_server_stop(&srv);
    mock_stop(&mocks);
    ev_platform_shutdown();
    FILE *src = fopen(logpath, "rb"), *dst = fopen(out, "wb");
    if (!src || !dst) {
        printf("cannot copy %s to %s\n", logpath, out);
        return 1;
    }
    char buf[65536];
    size_t n, total = 0;
    while ((n = fread(buf, 1, sizeof buf, src)) > 0) {
        fwrite(buf, 1, n, dst);
        total += n;
    }
    fclose(src);
    fclose(dst);
    remove(logpath);
    printf("wrote %s (%lu KiB)\n", out, (unsigned long)(total / 1024));
    return 0;
}
