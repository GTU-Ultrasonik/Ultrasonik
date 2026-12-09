/*
 * Ultrasonik gateway: UDP from the rig, HTTP + WebSocket for browsers, session log, replay.
 *
 *   gateway [--config config/gateway.json]
 *   gateway --replay logs/session_....jsonl [--speed 1] [--loop] [--exit-after-replay]
 *
 * Open http://localhost:8080/ for the dashboard. In replay mode no command is ever sent to
 * a module. Ctrl+C stops it cleanly (browsers are told, the log is flushed).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ev.h"
#include "gw_server.h"

static void usage(void)
{
    printf("usage: gateway [--config FILE] [--replay LOG [--speed X] [--loop] [--exit-after-replay]]\n"
           "               [--http-port N] [--udp-port N] [--log-dir DIR] [--web-dir DIR] [--no-log]\n");
}

int main(int argc, char **argv)
{
    gw_server_cfg cfg;
    gw_server_cfg_defaults(&cfg);
    int exit_after_replay = 0;
    long http_port = -1, udp_port = -1;
    const char *log_dir = NULL, *web_dir = NULL, *config = NULL;
    int no_log = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--config") && v) config = argv[++i];
        else if (!strcmp(a, "--replay") && v) snprintf(cfg.replay_file, sizeof cfg.replay_file, "%s", argv[++i]);
        else if (!strcmp(a, "--speed") && v) cfg.speed = atof(argv[++i]);
        else if (!strcmp(a, "--loop")) cfg.loop_replay = 1;
        else if (!strcmp(a, "--exit-after-replay")) exit_after_replay = 1;
        else if (!strcmp(a, "--http-port") && v) http_port = atol(argv[++i]);
        else if (!strcmp(a, "--udp-port") && v) udp_port = atol(argv[++i]);
        else if (!strcmp(a, "--log-dir") && v) log_dir = argv[++i];
        else if (!strcmp(a, "--web-dir") && v) web_dir = argv[++i];
        else if (!strcmp(a, "--no-log")) no_log = 1;
        else {
            usage();
            return 2;
        }
    }
    if (config && gw_server_load_config(&cfg, config) != 0) {
        fprintf(stderr, "gateway: cannot read %s\n", config);
        return 2;
    }
    if (http_port >= 0) cfg.http_port = (uint16_t)http_port;
    if (udp_port >= 0) cfg.udp_port = (uint16_t)udp_port;
    if (log_dir) snprintf(cfg.log_dir, sizeof cfg.log_dir, "%s", log_dir);
    if (web_dir) snprintf(cfg.web_dir, sizeof cfg.web_dir, "%s", web_dir);
    if (no_log) cfg.log_enabled = 0;

    ev_platform_init();
    static ev_loop loop;
    static gw_server srv;
    ev_loop_init(&loop);
    if (gw_server_start(&srv, &loop, &cfg) != 0) {
        ev_platform_shutdown();
        return 1;
    }
    printf("READY http=%u udp=%u log=%s\n", srv.cfg.http_port, srv.cfg.udp_port,
           srv.log_open ? srv.log.path : "off");
    printf("dashboard: http://localhost:%u/   (Ctrl+C stops)\n", srv.cfg.http_port);
    fflush(stdout);
    while (!ev_stop_requested() && !(exit_after_replay && srv.replay_done)) ev_run_once(&loop, 100.0);
    gw_server_stop(&srv);
    ev_platform_shutdown();
    return 0;
}
