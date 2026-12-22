/*
 * The two network senders around the board in the HIL run:
 *   operator   stands in for M5: Reset, then Start (retried until accepted), extra commands
 *              at set times; reads the acks and the 30 Hz status
 *   M4         target_points at 30 Hz, 200 ms ahead, on its own clock: a level that can change
 *              at set times (step), plus a sine wave (targets), with a random network delay
 * plus the few JSON readers m3_hil needs for the board's own ack and status messages.
 */
#ifndef HIL_OP_H
#define HIL_OP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hil_rig.h" /* hil_rng_t */

#ifdef __cplusplus
extern "C" {
#endif

/* ---- datagrams for one millisecond */
#define HIL_DGRAM_MAX 1400u
#define HIL_DGRAMS 16u
typedef struct {
    char d[HIL_DGRAMS][HIL_DGRAM_MAX];
    size_t len[HIL_DGRAMS];
    unsigned n;
} hil_dgrams_t;
void hil_dgram_push(hil_dgrams_t *out, const char *s, int len); /* dropped when out is full */

/* ---- JSON readers: the first "key": at any depth, so only for keys that occur once */
bool hil_json_num(const char *s, size_t n, const char *key, double *out);
bool hil_json_str(const char *s, size_t n, const char *key, char *out, size_t cap);
bool hil_json_bool(const char *s, size_t n, const char *key, bool *out);

/* ---- operator (M5) */
#define HIL_OP_EXTRA 32u
#define HIL_OP_RID 4096u
#define HIL_OP_ACKS_CAP (64u * 1024u)
#define HIL_OP_RETRY_S 0.3
#define HIL_OP_ACK_LOG 64u

typedef struct { /* the fields of one ack that the checks need */
    char cmd[16], param[24], reason[24];
    bool ok, have_applied;
    double applied;
} hil_ack_t;

typedef struct {
    uint32_t session;
    uint32_t next_id;
    char sent[HIL_OP_RID][8];     /* command name by request_id (modulo) */
    double next_try;
    bool reset_ok;
    bool started;
    double started_at;
    unsigned n_starts;
    double start_times[8];        /* every accepted Start: the first, then after each recovery */
    struct {
        double at;
        char cmd[16];
        char fields[128];         /* extra JSON fields, e.g. "\"param\":\"kp\",\"value\":1.2" */
        bool done;
    } extra[HIL_OP_EXTRA];
    unsigned n_extra;
    /* received */
    char acks[HIL_OP_ACKS_CAP];   /* every ack as received, comma separated (a JSON array body) */
    size_t acks_len;
    unsigned n_acks;              /* acks in it */
    unsigned n_acks_seen;         /* every ack, also after acks is full */
    hil_ack_t ack_log[HIL_OP_ACK_LOG]; /* the last ones, parsed: ack k is at k % HIL_OP_ACK_LOG */
    char status[HIL_DGRAM_MAX + 1]; /* last status as received */
    size_t status_len;
    bool have_status;
    char state[16];               /* "state" of the last status */
    char fault[24];               /* "fault" of the last status (the cause) */
    double status_rx_s;           /* when the last status arrived */
    double status_t_s;            /* the board's own time in it ("t") */
    bool have_target;
    double target_mm;             /* "target_mm" of the last status */
    unsigned n_status;
    unsigned bad_json;
} hil_op_t;

void hil_op_init(hil_op_t *o);
void hil_op_schedule(hil_op_t *o, double at, const char *cmd, const char *fields);
void hil_op_step(hil_op_t *o, double now, hil_dgrams_t *out);
/* Datagrams from the board, each followed by '\n'. */
void hil_op_receive(hil_op_t *o, double now, const char *udp, size_t len);
/* No Reset and Start by itself: a person gives the commands (hil_op_schedule at now). */
void hil_op_manual(hil_op_t *o);
/* Recover after a fault the normal way: Reset (retried while refused), then Start. */
void hil_op_restart(hil_op_t *o, double now);

/* ---- M4: a level (that can change at set times) plus an optional sine wave */
#define HIL_LEVEL_CHANGES 16u
#define HIL_LEVEL_IN_FLIGHT 64u /* 2 s of delay at 30 Hz */
typedef struct {
    uint32_t session;
    int64_t clock_offset_ms;      /* the sender's clock is not the board's */
    double next_send;
    struct {
        double at, mm;
    } changes[HIL_LEVEL_CHANGES];
    unsigned n_changes;
    double wave_from_s, amp_mm, freq_hz; /* amp 0: no wave */
    double max_delay_s;           /* each datagram is delayed by uniform(0, max_delay) */
    hil_rng_t rng;
    struct {
        double due;
        char d[HIL_DGRAM_MAX];
        size_t len;
    } in_flight[HIL_LEVEL_IN_FLIGHT];
    unsigned n_in_flight;
    unsigned sent;
} hil_level_t;

void hil_level_init(hil_level_t *l, double level_mm, uint64_t clock_seed);
/* the targets scenario: a sine wave from from_s on, sent with a random delay up to max_delay_s */
void hil_level_wave(hil_level_t *l, double from_s, double amp_mm, double freq_hz, double max_delay_s);
void hil_level_set(hil_level_t *l, double at, double mm);
double hil_level_at(const hil_level_t *l, double t);
void hil_level_step(hil_level_t *l, double now, hil_dgrams_t *out);

#ifdef __cplusplus
}
#endif
#endif
