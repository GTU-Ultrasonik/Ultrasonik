#include "console_cmd.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hil_op.h" /* the JSON readers */

/* Splits into at most 4 words of name and number characters; 0 for anything else. */
static int words(const char *line, char w[4][32])
{
    int n = 0;
    while (*line) {
        if (isspace((unsigned char)*line)) {
            line++;
            continue;
        }
        if (n == 4) return 0;
        size_t k = 0;
        for (; *line && !isspace((unsigned char)*line); line++) {
            if (!isalnum((unsigned char)*line) && !strchr("_.+-", *line)) return 0; /* nothing to escape in JSON */
            if (k + 1 >= sizeof w[0]) return 0;
            w[n][k++] = *line;
        }
        w[n++][k] = '\0';
    }
    return n;
}

size_t console_command(const char *line, uint32_t session, uint32_t t_ms, uint32_t request_id, char *out, size_t cap)
{
    char w[4][32], extra[96] = "";
    int n = words(line, w);
    if (n == 2 && !strcmp(w[0], "mode")) {
        snprintf(extra, sizeof extra, ",\"mode\":\"%s\"", w[1]);
    } else if (n == 3 && !strcmp(w[0], "set")) {
        char *end;
        double v = strtod(w[2], &end);
        if (*end == '\0' && isfinite(v))
            snprintf(extra, sizeof extra, ",\"param\":\"%s\",\"value\":%.9g", w[1], v);
        else
            snprintf(extra, sizeof extra, ",\"param\":\"%s\",\"value\":\"%s\"", w[1], w[2]);
    } else if (n != 1 || (strcmp(w[0], "reset") && strcmp(w[0], "start") && strcmp(w[0], "stop"))) {
        return 0;
    }
    int len = snprintf(out, cap, "{\"type\":\"command\",\"src\":\"m5\",\"session\":%lu,\"t\":%lu,\"request_id\":%lu,\"cmd\":\"%s\"%s}",
                       (unsigned long)session, (unsigned long)t_ms, (unsigned long)request_id, w[0], extra);
    return len > 0 && (size_t)len < cap ? (size_t)len : 0;
}

static double num(const char *s, size_t n, const char *key)
{
    double v = 0.0;
    hil_json_num(s, n, key, &v);
    return v;
}

void console_status_line(const char *s, size_t n, unsigned per_s, char *out, size_t cap)
{
    char state[16] = "?", fault[24] = "?", mode[16] = "?";
    bool stuck = false;
    hil_json_str(s, n, "state", state, sizeof state);
    hil_json_str(s, n, "fault", fault, sizeof fault);
    hil_json_str(s, n, "mode", mode, sizeof mode);
    hil_json_bool(s, n, "ball_stuck", &stuck);
    int k = snprintf(out, cap, "%-6s fault=%-14s mode=%-4s h=%6.1f target=%6.1f rpm=%4.0f m1=%.0f m1_fault=%.0f stuck=%s",
                     state, fault, mode, num(s, n, "h_used_mm"), num(s, n, "target_mm"), num(s, n, "rpm"),
                     num(s, n, "m1_state"), num(s, n, "m1_fault_code"), stuck ? "yes" : "no");
    if (k > 0 && (size_t)k < cap && !strcmp(mode, "game"))
        k += snprintf(out + k, cap - (size_t)k, " | game phase=%.0f zone=%.0f score=%.0f", num(s, n, "game_phase"),
                      num(s, n, "game_zone"), num(s, n, "game_score"));
    if (k > 0 && (size_t)k < cap)
        snprintf(out + k, cap - (size_t)k, " | %u/s | lat_max_us=%.0f over5ms=%.0f lost=%.0f heights=%.0f net_bad=%.0f",
                 per_s, num(s, n, "lat_max_us"), num(s, n, "lat_over_5ms"), num(s, n, "heights_lost"),
                 num(s, n, "heights_used"), num(s, n, "net_bad"));
}

void console_ack_line(const char *s, size_t n, char *out, size_t cap)
{
    char cmd[16] = "?", reason[32] = "?";
    bool ok = false, pending = false;
    double applied;
    hil_json_str(s, n, "cmd", cmd, sizeof cmd);
    hil_json_str(s, n, "reason", reason, sizeof reason);
    hil_json_bool(s, n, "ok", &ok);
    hil_json_bool(s, n, "pending", &pending);
    int k = snprintf(out, cap, "  ack #%.0f %s: %s (%s)%s", num(s, n, "request_id"), cmd, ok ? "ok" : "REFUSED", reason,
                     pending ? " pending" : "");
    if (k > 0 && (size_t)k < cap && hil_json_num(s, n, "applied", &applied))
        snprintf(out + k, cap - (size_t)k, " applied=%g", applied);
}
