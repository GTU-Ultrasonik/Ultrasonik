/*
 * Dashboard-to-ball trace (IT-07, T5.9b): for one parameter change in a session log, the five
 * events on the gateway's receive clock - command, ack, target change in M3's status,
 * blower-speed change, ball within 20 mm of the new target - and the samples around them.
 * The log is streamed twice; only the samples near the change are kept.
 */
#ifndef GW_TRACE_H
#define GW_TRACE_H

#define GW_TRACE_NEV 5
extern const char *const GW_TRACE_EVENTS[GW_TRACE_NEV];

typedef struct {
    double *t, *v;
    int n, cap;
} gw_series;

typedef struct {
    long rid;
    char param[64], value[64], module[8];
    double t_cmd;
    double times[GW_TRACE_NEV]; /* gateway ms; < 0 = not found */
    double new_target;          /* NaN if none */
    int complete, in_order;
    gw_series target, rpm, height; /* graph samples within -1.5 s .. +15 s of the command */
} gw_trace_result;

/* param: NULL = any; rid < 0 = any. Returns 0, -1 (cannot read), -2 (no matching command). */
int gw_trace(const char *log, const char *param, long rid, int occurrence, gw_trace_result *r);
void gw_trace_free(gw_trace_result *r);

#endif
