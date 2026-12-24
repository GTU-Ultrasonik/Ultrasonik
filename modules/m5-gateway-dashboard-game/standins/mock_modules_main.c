/*
 * Mock M2, M3 and M4 as a standalone program (stand-ins for testing M5 alone).
 *
 *   mock_modules                      all three, gateway on 127.0.0.1:5010
 *   mock_modules --silent m4          m4 sends data but ignores commands
 *   mock_modules --only m2,m3         m4 stays silent (shown offline)
 *   mock_modules --gateway HOST:PORT --duration SECONDS
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ev.h"
#include "mock.h"

int main(int argc, char **argv)
{
    char host[64] = "127.0.0.1";
    unsigned port = 5010;
    const char *only = "m2,m3,m4", *silent = "";
    double duration = -1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--gateway") && i + 1 < argc) {
            const char *v = argv[++i], *colon = strrchr(v, ':');
            if (colon) {
                snprintf(host, sizeof host, "%.*s", (int)(colon - v), v);
                port = (unsigned)atoi(colon + 1);
            }
        } else if (!strcmp(argv[i], "--only") && i + 1 < argc) only = argv[++i];
        else if (!strcmp(argv[i], "--silent") && i + 1 < argc) silent = argv[++i];
        else if (!strcmp(argv[i], "--duration") && i + 1 < argc) duration = atof(argv[++i]);
        else {
            printf("usage: mock_modules [--gateway HOST:PORT] [--only m2,m3,m4] [--silent m4] [--duration S]\n");
            return 2;
        }
    }
    ev_platform_init();
    static ev_loop loop;
    static mock_modules mocks;
    ev_loop_init(&loop);
    if (mock_start(&mocks, &loop, host, (uint16_t)port, only, silent, NULL) != 0) return 1;
    printf("mock modules running; Ctrl+C to stop\n");
    fflush(stdout);
    double end = duration > 0 ? ev_now_ms() + duration * 1000.0 : -1;
    while (!ev_stop_requested() && (end < 0 || ev_now_ms() < end)) ev_run_once(&loop, 100.0);
    mock_stop(&mocks);
    ev_platform_shutdown();
    return 0;
}
