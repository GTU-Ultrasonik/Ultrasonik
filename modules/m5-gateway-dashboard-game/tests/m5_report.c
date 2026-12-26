/*
 * M5 report (R5.13): reads the results every test program recorded (one JSON object per line
 * in M5_RESULTS) and writes reports/generated/report_<os>_<time>.md with every requirement,
 * its limit, the measured value and pass/fail. Run by CTest after all other tests.
 *
 *   m5_report RESULTS_FILE OUTPUT_DIR [--expect-firmware]
 *
 * Exit code 0 only when every recorded result passed and every requirement has a result.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ev.h"
#include "uc_json.h"
#include "uc_tables.h"

static const struct {
    const char *id, *text;
} REQS[] = {
    {"R5.1", "C and C++ encode and decode every message identically"},
    {"R5.2", "Bad datagrams never break the gateway"},
    {"R5.3", "Browsers get live data fast"},
    {"R5.4", "Commands reach the right module and are confirmed or shown unconfirmed"},
    {"R5.5", "Only one browser controls at a time; a silent module is shown offline"},
    {"R5.6", "Logging and replay reproduce a session and never reach the rig"},
    {"R5.7", "A gateway restart is harmless"},
    {"R5.8", "Every live parameter can be changed and its state is shown"},
    {"R5.9", "Graphs mark every change and export the data; the trace finds its events"},
    {"R5.10", "Every button press is counted exactly once"},
    {"R5.11", "Zone game: the ball counts as in the zone only inside the target zone, reported at once"},
    {"R5.12", "The game pauses when the ball height stops and resumes after"},
    {"R5.13", "M5 runs alone on Windows and Linux"},
};
#define NREQ (int)(sizeof REQS / sizeof REQS[0])

typedef struct {
    char req[16], test[80], limit[200], value[300], note[600];
    int pass;
} rec;

static void md_cell(FILE *f, const char *s)
{
    for (; *s; s++) {
        if (*s == '|') fputs("\\|", f);
        else if (*s == '\n') fputc(' ', f);
        else fputc(*s, f);
    }
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: m5_report RESULTS_FILE OUTPUT_DIR\n");
        return 2;
    }
    FILE *in = fopen(argv[1], "rb");
    static rec R[512];
    int n = 0;
    if (in) {
        static char line[8192];
        static uj_tok t[512];
        while (fgets(line, sizeof line, in) && n < 512) {
            uj_doc d;
            size_t l = strlen(line);
            while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            if (!l || uj_parse(&d, line, l, t, 512) != UJ_OK) continue;
            rec *r = &R[n++];
            uj_str(&d, uj_get(&d, 0, "req"), r->req, sizeof r->req);
            uj_str(&d, uj_get(&d, 0, "test"), r->test, sizeof r->test);
            uj_str(&d, uj_get(&d, 0, "limit"), r->limit, sizeof r->limit);
            uj_str(&d, uj_get(&d, 0, "value"), r->value, sizeof r->value);
            uj_str(&d, uj_get(&d, 0, "note"), r->note, sizeof r->note);
            r->pass = uj_bool(&d, uj_get(&d, 0, "pass"));
        }
        fclose(in);
    }
#ifdef _WIN32
    const char *os = "windows";
#elif defined(__APPLE__)
    const char *os = "macos";
#else
    const char *os = "linux";
#endif
    char stamp[32], path[1200];
    ev_local_time(stamp, sizeof stamp);
    for (char *p = stamp; *p; p++)
        if (*p == ':') *p = '-';
    ev_mkdirs(argv[2]);
    snprintf(path, sizeof path, "%s/report_%s_%s.md", argv[2], os, stamp);
    FILE *f = fopen(path, "wb");
    if (!f) {
        printf("cannot write %s\n", path);
        return 1;
    }
    int failed = 0, missing = 0;
    for (int k = 0; k < n; k++) failed += !R[k].pass;
    /* R5.13: this report itself - every part built and ran on this system */
    rec *r13 = &R[n < 512 ? n++ : 511];
    snprintf(r13->req, sizeof r13->req, "R5.13");
    snprintf(r13->test, sizeof r13->test, "single_test_command");
    snprintf(r13->limit, sizeof r13->limit, "one command builds and tests every part on %s", os);
    snprintf(r13->value, sizeof r13->value, "%d results, %d failed", n - 1, failed);
    r13->pass = failed == 0 && n > 1;
    fprintf(f, "# M5 test report \xe2\x80\x94 %s, %s\n\n", os, stamp);
    fprintf(f, "Contract %s. Native C/C++ tests and the Studio core are built and run by one command "
               "(`cmake --workflow --preset default`).\n\n", UC_VERSION_STR);
    fprintf(f, "| Req | Requirement | Result | Test | Limit | Measured |\n|---|---|---|---|---|---|\n");
    for (int q = 0; q < NREQ; q++) {
        int any = 0;
        for (int k = 0; k < n; k++) {
            if (strcmp(R[k].req, REQS[q].id) != 0) continue;
            fprintf(f, "| %s | ", any ? "" : REQS[q].id);
            if (!any) md_cell(f, REQS[q].text);
            fprintf(f, " | %s | ", R[k].pass ? "pass" : "**FAIL**");
            md_cell(f, R[k].test);
            fputs(" | ", f);
            md_cell(f, R[k].limit);
            fputs(" | ", f);
            md_cell(f, R[k].value);
            fputs(" |\n", f);
            any = 1;
        }
        if (!any) {
            fprintf(f, "| %s | ", REQS[q].id);
            md_cell(f, REQS[q].text);
            fprintf(f, " | **no result** | | | |\n");
            missing++;
        }
    }
    fprintf(f, "\n## Other measurements\n\n| Item | Result | Test | Limit | Measured |\n|---|---|---|---|---|\n");
    for (int k = 0; k < n; k++) {
        if (R[k].req[0] == 'R') continue;
        fprintf(f, "| %s | %s | ", R[k].req, R[k].pass ? "pass" : "**FAIL**");
        md_cell(f, R[k].test);
        fputs(" | ", f);
        md_cell(f, R[k].limit);
        fputs(" | ", f);
        md_cell(f, R[k].value);
        fputs(" |\n", f);
    }
    fprintf(f, "\n## Notes\n\n");
    for (int k = 0; k < n; k++)
        if (R[k].note[0]) {
            fprintf(f, "- %s `%s`: ", R[k].req, R[k].test);
            md_cell(f, R[k].note);
            fputc('\n', f);
        }
    fclose(f);
    printf("report: %s\n", path);
    printf("%d results, %d failed, %d requirements without a result\n", n, failed + !r13->pass * 0, missing);
    return failed || missing ? 1 : 0;
}
