/* Internal state for the Studio controls and plots. */
#ifndef DASH_INTERNAL_H
#define DASH_INTERNAL_H
#include "dash.h"

#define MAX_PARAMS 32
#define MAX_RO 16
#define MAX_MODES 8
#define MAX_ACT 30
#define MAX_PENDING 64
#define NCOL 7
#define MAX_ROWS (30 * 60 * 15) /* 15 min at 30 rows/s */
#define MAX_MARKERS 500

enum { COL_TARGET, COL_FILT, COL_RAW, COL_MODEL, COL_RPM, COL_WANTED, COL_ERR };

typedef struct {
    char name[32], owner[4], unit[12], label[40], disp_unit[8];
    char what[320], up[200], down[200];
    double min, max, step, def, scale;
    double confirmed; /* NaN = unknown */
    double slider;    /* shown value (while dragging or after a refusal it differs) */
    char badge[16];   /* "", "pending", "refused", "unconfirmed" */
    char badge_text[48];
} param_t;

typedef struct {
    int req;
    char cmd[16], param[32];
} pend_t;

typedef struct {
    int conn;
    int client, controller; /* 0 = none */
    int replay, simulation, zone_demo;
    double seen[3]; /* browser timestamps for height, status and model_height */
    char contract[16];
    /* latest rig values */
    char st_state[16], st_fault[24], st_mode[16];
    int have_status, ball_stuck, m1_fault_code, have_m1_fault_code;
    int game_zone, game_in_zone, have_game_zone, game_score, game_phase;
    double fps;
    int have_fps;
    int online[3];
    double last_data;
    int req;
    pend_t pending[MAX_PENDING];
    int npending;
    char mode[16]; /* last confirmed dashboard mode */
    param_t params[MAX_PARAMS];
    int nparams;
    char ro_name[MAX_RO][32];
    double ro_value[MAX_RO];
    int nro;
    char modes[MAX_MODES][12];
    int nmodes;
    char act[MAX_ACT][120];
    unsigned activity_id, hello_id;
    int nact; /* newest first */
    int window_s;
    /* restore defaults in progress */
    int restore_list[MAX_PARAMS];
    int restore_n, restore_i;
    double restore_next;
    int dialog; /* 1 = "restore defaults?" */
} dash_model;

const dash_model *dash_model_get(void);
void dash_format_value(int index, double value, char *out, size_t cap);
#endif
