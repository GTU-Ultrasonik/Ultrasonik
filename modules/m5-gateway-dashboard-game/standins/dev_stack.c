/*
 * Gateway + mock M2/M3/M4 in one process and one event loop: the M5 demo without the rig.
 *
 *   dev_stack                                  http://localhost:8080
 *   dev_stack --replay fixtures/session_demo.jsonl --loop
 *   dev_stack --http-port 8081 --silent m4      (a module that never answers)
 *   dev_stack --http-port 8082 --only m2,m3      (m4 shown offline)
 *
 * The mock modules listen on free ports chosen by the OS, so nothing clashes with a real
 * module on this machine. Prints READY when serving; Ctrl+C stops.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ev.h"
#include "gw_server.h"
#include "mock.h"

static void usage(void)
{
    printf("usage: dev_stack [--host H] [--http-port N] [--only m2,m3,m4] [--silent m4]\n"
           "                 [--replay LOG [--speed X] [--loop]] [--duration S]\n"
           "                 [--log-dir DIR] [--web-dir DIR] [--no-log] [--zone-demo]\n");
}

int main(int argc, char **argv)
{
    gw_server_cfg cfg;
    gw_server_cfg_defaults(&cfg);
    const char *only = "m2,m3,m4", *silent = "";
    double duration = -1;
    int zone_demo = 0;
    snprintf(cfg.http_host, sizeof cfg.http_host, "127.0.0.1");
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        int has = i + 1 < argc;
        if (!strcmp(a, "--host") && has) snprintf(cfg.http_host, sizeof cfg.http_host, "%s", argv[++i]);
        else if (!strcmp(a, "--http-port") && has) cfg.http_port = (uint16_t)atoi(argv[++i]);
        else if (!strcmp(a, "--only") && has) only = argv[++i];
        else if (!strcmp(a, "--silent") && has) silent = argv[++i];
        else if (!strcmp(a, "--replay") && has) snprintf(cfg.replay_file, sizeof cfg.replay_file, "%s", argv[++i]);
        else if (!strcmp(a, "--speed") && has) cfg.speed = atof(argv[++i]);
        else if (!strcmp(a, "--loop")) cfg.loop_replay = 1;
        else if (!strcmp(a, "--duration") && has) duration = atof(argv[++i]);
        else if (!strcmp(a, "--log-dir") && has) snprintf(cfg.log_dir, sizeof cfg.log_dir, "%s", argv[++i]);
        else if (!strcmp(a, "--web-dir") && has) snprintf(cfg.web_dir, sizeof cfg.web_dir, "%s", argv[++i]);
        else if (!strcmp(a, "--no-log")) cfg.log_enabled = 0;
        else if (!strcmp(a, "--zone-demo")) zone_demo = 1;
        else {
            usage();
            return 2;
        }
    }
    ev_platform_init();
    static ev_loop loop;
    static mock_modules mocks;
    static gw_server srv;
    ev_loop_init(&loop);
    int live = cfg.replay_file[0] == '\0';
    cfg.core.simulation = live;
    cfg.core.zone_demo = live && zone_demo;
    if (live) {
        static const uint16_t any[3] = {0, 0, 0};
        if (mock_start(&mocks, &loop, "127.0.0.1", 0, only, silent, any) != 0) return 1;
        mocks.zone_demo = zone_demo;
        for (int k = 0; k < 3; k++) {
            snprintf(cfg.core.dest[k].host, sizeof cfg.core.dest[k].host, "127.0.0.1");
            cfg.core.dest[k].port = mocks.port[k];
        }
    }
    snprintf(cfg.bind_host, sizeof cfg.bind_host, "127.0.0.1");
    cfg.udp_port = 0;
    if (gw_server_start(&srv, &loop, &cfg) != 0) {
        if (live) mock_stop(&mocks);
        return 1;
    }
    mocks.gw_port = srv.cfg.udp_port;
    printf("READY http://%s:%u/  log=%s\n", strcmp(cfg.http_host, "127.0.0.1") ? cfg.http_host : "localhost",
           srv.cfg.http_port, srv.log_open ? srv.log.path : "off");
    printf("(Ctrl+C stops)\n");
    fflush(stdout);
    double end = duration > 0 ? ev_now_ms() + duration * 1000.0 : -1;
    while (!ev_stop_requested() && (end < 0 || ev_now_ms() < end)) ev_run_once(&loop, 100.0);
    gw_server_stop(&srv);
    if (live) mock_stop(&mocks);
    ev_platform_shutdown();
    return 0;
}
