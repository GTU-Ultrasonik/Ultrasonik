/*
 * Ultrasonik contract: file formats handed between modules, and their validators.
 *
 * Session log (M5 gateway): JSON lines. Line 1 is a header
 *   {"log":"ultrasonik-session","contract":"<version>","started":"<YYYY-MM-DDTHH-MM-SS>"}
 * then one record per line: {"rx":<gateway ms since start>,"dir":"in"|"out"|"note",
 *   "peer":"<m2|m3|m4|browser|gateway>","msg":{...}}.
 * Characterization dataset (M1 tool -> M4, M3): CSV with the columns of UC_DATASET_COLUMNS;
 *   empty height cells mean "no height".
 * Model parameter file (M4 -> M3 simulator): JSON
 *   {"model":"ultrasonik-plant","version":1,"coefficients":{name:number},"source":"..."}.
 *
 * Validators report problems through a callback, so a file of any length is checked in
 * one streaming pass with constant memory.
 */
#ifndef UC_FILES_H
#define UC_FILES_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UC_LOG_KIND "ultrasonik-session"
#define UC_MODEL_KIND "ultrasonik-plant"
#define UC_DATASET_COLUMNS "t_ms,test,run,cmd_rpm,top_level,direct_pwm_pm,rpm,bottom_power_pm,top_power_pm,m1_state,height_mm,height_valid"

typedef void (*uc_report_fn)(void *ctx, const char *problem);

/* "2026-12-04T14:30:05" -> "session_2026-12-04_14-30-05.jsonl"; returns 0 if unsafe. */
int uc_log_file_name(const char *started, char *out, size_t cap);

/* Line-by-line session log check. */
typedef struct {
    long line;
    double last_rx;
    int check_messages;
    int problems;
    uc_report_fn report;
    void *ctx;
} uc_logcheck;
void uc_logcheck_init(uc_logcheck *c, int check_messages, uc_report_fn report, void *ctx);
void uc_logcheck_line(uc_logcheck *c, const char *line, size_t n);

/* Whole-text checks; return the number of problems. */
int uc_validate_dataset_text(const char *text, size_t n, uc_report_fn report, void *ctx);
int uc_validate_model_text(const char *text, size_t n, uc_report_fn report, void *ctx);

#ifdef __cplusplus
}
#endif
#endif
