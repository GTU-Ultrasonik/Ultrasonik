/*
 * Test results for the M5 report: every measured requirement is printed as one line and, when
 * the environment variable M5_RESULTS names a file, appended to it as JSON (one object per
 * line). The report program reads that file.
 */
#ifndef UC_RESULTS_H
#define UC_RESULTS_H

#include <stdio.h>
#include <stdlib.h>

#include "uc_json.h"

static int res_failures;

static void res_record(const char *req, const char *test, const char *limit, const char *value, int pass,
                       const char *note)
{
    printf("RESULT %s | %s | %s | %s | %s\n", req, pass ? "PASS" : "FAIL", test, limit, value);
    if (note && note[0]) printf("       %s\n", note);
    fflush(stdout);
    if (!pass) res_failures++;
    const char *path = getenv("M5_RESULTS");
    if (!path || !path[0]) return;
    FILE *f = fopen(path, "ab");
    if (!f) return;
    char buf[4096];
    uj_w w;
    uj_w_init(&w, buf, sizeof buf);
    uj_w_obj(&w);
    uj_w_key(&w, "req"); uj_w_str(&w, req);
    uj_w_key(&w, "test"); uj_w_str(&w, test);
    uj_w_key(&w, "limit"); uj_w_str(&w, limit);
    uj_w_key(&w, "value"); uj_w_str(&w, value);
    uj_w_key(&w, "pass"); uj_w_bool(&w, pass);
    uj_w_key(&w, "note"); uj_w_str(&w, note ? note : "");
    uj_w_obj_end(&w);
    int n = uj_w_finish(&w);
    if (n > 0) {
        fwrite(buf, 1, (size_t)n, f);
        fputc('\n', f);
    }
    fclose(f);
}

#endif
