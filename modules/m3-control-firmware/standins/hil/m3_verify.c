/*
 * m3_verify: the verification suites of M3, each with one report (Markdown and JSON).
 *
 *   m3_verify software     unit tests (--tests DIR) and every HIL scenario, by requirement; the
 *                          single command's report (R3.13). --firmware: builds the ESP32 images too
 *   m3_verify safety       110 failure runs: 20 seeds of each height loss, 10 of each M1 failure
 *   m3_verify performance  hold at three heights, step, +-30 % model, targets, 600 s of fan_cmd timing
 *   m3_verify board        every scenario on the REAL board (about 5 min; ports: config/hil_config.json)
 *       --r33 600          plus R3.3: 10 min with Wi-Fi load     --no-game   no adapter on GPIO26/27
 *       --only NAME        one scenario (can be repeated)        and m3_hil's real-board options
 *
 * Output: --output-dir (reports/generated)/verify_<suite>_<time>/. Exit 0: everything passed.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "hil_plot.h"
#include "hil_run.h"
#include "host.h"

#ifdef _WIN32
#define popen _popen
#define pclose _pclose
#define SYSTEM "Windows"
#define QUIET " 2>NUL"
#else
#define SYSTEM "Linux"
#define QUIET " 2>/dev/null"
#endif

#ifndef M3_UNIT_TESTS
#define M3_UNIT_TESTS "" /* names, comma separated; set by CMakeLists.txt */
#endif

typedef struct {
    const char *name;
    const char *argv[12]; /* m3_hil options, NULL terminated */
} case_t;

static const case_t SOFTWARE[] = {
    {"start_and_status", {"--scenario", "hold", "--duration", "6", "--settle", "4"}},
    {"hold_bad_data", {"--scenario", "hold", "--duration", "35", "--noise-mm", "5", "--drop", "0.05"}},
    {"step", {"--scenario", "step"}},
    {"targets", {"--scenario", "targets", "--duration", "40"}},
    {"commands", {"--scenario", "commands", "--duration", "18"}},
    {"game", {"--scenario", "game"}},
    {"camera_loss", {"--scenario", "camera_loss", "--duration", "16"}},
    {"bridged_only", {"--scenario", "bridged_only", "--duration", "16"}},
    {"repeated_frame", {"--scenario", "repeated_frame", "--duration", "16"}},
    {"m2_restart", {"--scenario", "m2_restart", "--duration", "16"}},
    {"m1_fault", {"--scenario", "m1_fault", "--duration", "16"}},
    {"estop", {"--scenario", "estop", "--duration", "16"}},
    {"fan_state_lost", {"--scenario", "fan_state_lost", "--duration", "16"}},
    {NULL, {NULL}}};
static const case_t PERFORMANCE[] = {
    {"hold_300", {"--scenario", "hold", "--duration", "35", "--target", "300"}},
    {"hold_500", {"--scenario", "hold", "--duration", "35", "--target", "500"}},
    {"hold_700", {"--scenario", "hold", "--duration", "35", "--target", "700"}},
    {"step", {"--scenario", "step"}},
    {"robustness_07", {"--duration", "35", "--model-scale", "0.7", "--noise-mm", "5", "--drop", "0.05"}},
    {"robustness_10", {"--duration", "35", "--model-scale", "1.0", "--noise-mm", "5", "--drop", "0.05"}},
    {"robustness_13", {"--duration", "35", "--model-scale", "1.3", "--noise-mm", "5", "--drop", "0.05"}},
    {"targets", {"--scenario", "targets", "--duration", "40"}},
    {"commands", {"--scenario", "commands", "--duration", "18"}},
    {"timing", {"--scenario", "camera_loss", "--duration", "600", "--fault-at", "300"}},
    {NULL, {NULL}}};
/* T3.7 allows network delays up to 150 ms in total. The real Wi-Fi adds its own (reported as
 * net_delay_ms), so only 50 ms of random delay is added on the board. */
static const case_t BOARD[] = {
    {"hold_bad_data", {"--scenario", "hold", "--duration", "35", "--noise-mm", "5", "--drop", "0.05"}},
    {"step", {"--scenario", "step"}},
    {"targets", {"--scenario", "targets", "--duration", "40", "--max-delay", "0.050"}},
    {"commands", {"--scenario", "commands", "--duration", "18"}},
    {"camera_loss", {"--scenario", "camera_loss", "--duration", "16"}},
    {"bridged_only", {"--scenario", "bridged_only", "--duration", "16"}},
    {"m1_fault", {"--scenario", "m1_fault", "--duration", "16"}},
    {"estop", {"--scenario", "estop", "--duration", "16"}},
    {"fan_state_lost", {"--scenario", "fan_state_lost", "--duration", "16"}},
    {"game", {"--scenario", "game"}},
    {NULL, {NULL}}};
static const struct {
    const char *name;
    unsigned seeds;
} SAFETY[] = {{"camera_loss", 20}, {"bridged_only", 20}, {"repeated_frame", 20}, {"m2_restart", 20},
              {"m1_fault", 10},    {"estop", 10},        {"fan_state_lost", 10}};

static const char *const REQUIREMENTS[13] = {
    "PID computes exactly as designed",
    "States and reset sequence as in the table",
    "Every height used within 5 ms with Wi-Fi active (real board)",
    "fan_cmd at least every 10 ms, new sequence number",
    "Fault within 200 ms without a new real measurement",
    "Raw fallback without jump; at most 5 bridged",
    "Targets played on time despite network delay",
    "Holds and moves the simulated ball",
    "Gains robust to +-30 % model error and bad data",
    "Commands checked; safety limits locked; game only in game mode",
    "M1 fault / fan_state lost / E-stop -> fault; stuck-ball warning",
    "Holds the real ball (rig)",
    "Runs alone on Windows and Linux"};

/* ---- results */
typedef struct {
    char name[40];
    unsigned long seed;
    bool pass, ran;
    char state[8], dir[64], note[256];
    double err, p2p, off_ms;
    bool have_err, have_off;
    unsigned n_checks;
    hil_check_t checks[HIL_CHECKS];
} run_row_t;
static run_row_t rows[160];
static unsigned n_rows;

typedef struct {
    char suite[40], name[128];
    bool pass;
} unit_row_t;
static unit_row_t units[1024];
static unsigned n_units;

static hil_run_t run;
static char out_dir[384];

static void add_unit(const char *suite, const char *name, bool pass)
{
    if (n_units >= sizeof units / sizeof units[0]) return;
    snprintf(units[n_units].suite, sizeof units[0].suite, "%s", suite);
    snprintf(units[n_units].name, sizeof units[0].name, "%s", name);
    units[n_units++].pass = pass;
}

/* Runs one Unity program and reads its "file:line:name:PASS" lines. */
static void unit_program(const char *dir, const char *suite)
{
    char cmd[640], line[1024];
    char q = '"';
#ifdef _WIN32 /* cmd.exe drops the outer quotes */
    snprintf(cmd, sizeof cmd, "\"%c%s\\%s.exe%c\"", q, dir, suite, q);
#else
    snprintf(cmd, sizeof cmd, "%c%s/%s%c", q, dir, suite, q);
#endif
    unsigned before = n_units;
    int total = -1, failures = -1, ignored = -1;
    fflush(stdout);
    FILE *p = popen(cmd, "r");
    while (p && fgets(line, sizeof line, p)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (sscanf(line, "%d Tests %d Failures %d Ignored", &total, &failures, &ignored) == 3) continue;
        for (int ok = 0; ok < 2; ok++) {
            char *end = strstr(line, ok ? ":PASS" : ":FAIL");
            if (!end) continue;
            *end = '\0';
            char *name = strrchr(line, ':');
            add_unit(suite, name ? name + 1 : line, ok == 1);
            break;
        }
    }
    int rc = p ? pclose(p) : -1;
    if (rc != 0 || failures != 0 || ignored != 0 || total <= 0 || (unsigned)total != n_units - before)
        add_unit(suite, "<the program did not finish with every test passed>", false);
    printf("%-22s %d tests, %d failures\n", suite, total, failures);
}

static void unit_tests(const char *dir)
{
    char list[1024];
    snprintf(list, sizeof list, "%s", M3_UNIT_TESTS);
    for (char *s = strtok(list, ","); s; s = strtok(NULL, ",")) unit_program(dir, s);
    if (!n_units) add_unit("unit tests", "<none found>", false);
}

static bool one_run(const char *name, const char *const *argv, int argc, unsigned long seed, bool plot)
{
    if (n_rows >= sizeof rows / sizeof rows[0]) return false;
    run_row_t *w = &rows[n_rows++];
    memset(w, 0, sizeof *w);
    snprintf(w->name, sizeof w->name, "%s", name);
    snprintf(w->dir, sizeof w->dir, "%s_%lu", name, seed);
    w->seed = seed;
    char seed_text[24], dir[480];
    snprintf(seed_text, sizeof seed_text, "%lu", seed);
    snprintf(dir, sizeof dir, "%s/%s", out_dir, w->dir);
    const char *full[64];
    int n = 0;
    for (int i = 0; i < argc && n < 58; i++) full[n++] = argv[i];
    full[n++] = "--seed";
    full[n++] = seed_text;
    full[n++] = "--output-dir";
    full[n++] = dir;
    static hil_args_t a;
    if (hil_args_parse(&a, n, full, w->note, sizeof w->note) && hil_run_begin(&run, &a, w->note, sizeof w->note)) {
        run.no_plot = !plot;
        while (hil_run_step(&run)) {}
        w->pass = hil_run_finish(&run);
        w->ran = true;
        const hil_result_t *r = &run.res;
        snprintf(w->state, sizeof w->state, "%s", r->final_state);
        w->have_err = r->have_err;
        w->err = r->mean_err;
        w->p2p = r->p2p;
        w->have_off = r->have_off;
        w->off_ms = r->off_after_loss_ms;
        w->n_checks = run.n_checks;
        memcpy(w->checks, run.checks, sizeof w->checks);
    }
    printf("%s  %s, seed %lu%s%s\n", w->pass ? "PASS" : "FAIL", name, seed, w->note[0] ? ": " : "", w->note);
    for (unsigned i = 0; i < w->n_checks; i++)
        if (!w->checks[i].pass) printf("      FAIL  %s\n", w->checks[i].text);
    fflush(stdout);
    return w->pass;
}

static int count_args(const char *const *argv)
{
    int n = 0;
    while (n < 12 && argv[n]) n++;
    return n;
}

/* ---- the report */

static bool command_line(const char *cmd, char *out, size_t cap)
{
    out[0] = '\0';
    FILE *p = popen(cmd, "r");
    if (!p) return false;
    if (!fgets(out, (int)cap, p)) out[0] = '\0';
    char rest[256];
    while (fgets(rest, sizeof rest, p)) {}
    out[strcspn(out, "\r\n")] = '\0';
    return pclose(p) == 0;
}

/* tests and failures of requirement R3.k in the unit test names and the checks' texts */
static void requirement(unsigned k, unsigned *n, unsigned *failed)
{
    char in_name[16], in_text[16];
    *n = *failed = 0;
    snprintf(in_name, sizeof in_name, "R3_%u", k);
    snprintf(in_text, sizeof in_text, "R3.%u ", k);
    for (unsigned i = 0; i < n_units; i++)
        for (const char *p = units[i].name; (p = strstr(p, in_name)) != NULL; p++) {
            char next = p[strlen(in_name)];
            if (next >= '0' && next <= '9') continue; /* R3_1 is not R3_10 */
            ++*n;
            *failed += !units[i].pass;
            break;
        }
    for (unsigned i = 0; i < n_rows; i++) {
        if (k == 13) { /* every run is one: the module alone, with its stand-ins */
            ++*n;
            *failed += !rows[i].pass;
        }
        for (unsigned c = 0; c < rows[i].n_checks; c++)
            if (!strncmp(rows[i].checks[c].text, in_text, strlen(in_text))) {
                ++*n;
                *failed += !rows[i].checks[c].pass;
            }
    }
}

static bool write_report(const char *suite, bool board, const char *firmware, bool firmware_ok, double seconds)
{
    char commit[64], dirty[256], path[512];
    if (!command_line("git rev-parse --short HEAD" QUIET, commit, sizeof commit)) snprintf(commit, sizeof commit, "unknown");
    command_line("git status --porcelain" QUIET, dirty, sizeof dirty);
    unsigned ok_runs = 0, ok_units = 0;
    for (unsigned i = 0; i < n_rows; i++) ok_runs += rows[i].pass;
    for (unsigned i = 0; i < n_units; i++) ok_units += units[i].pass;
    bool pass = n_rows > 0 && ok_runs == n_rows && ok_units == n_units && firmware_ok;

    snprintf(path, sizeof path, "%s/report.md", out_dir);
    FILE *f = fopen(path, "w");
    if (!f) return false;
    fprintf(f, "# M3 verification: %s\n\n**%s**\n\n- Commit: %s%s\n- System: " SYSTEM "\n- Board: %s\n", suite,
            pass ? "PASS" : "FAIL", commit, dirty[0] ? " + uncommitted changes" : "",
            board ? "real ESP32; ball, camera, blower and M1 simulated" : "virtual (the firmware's C core); no hardware");
    if (!strcmp(suite, "software")) fprintf(f, "- ESP32 firmware build: %s\n", firmware);
    if (n_units) fprintf(f, "- Unit tests: %u of %u passed\n", ok_units, n_units);
    fprintf(f, "- HIL runs: %u of %u passed\n- Time: %.0f s\n\n", ok_runs, n_rows, seconds);

    fputs("| Req | Requirement | Checks | Result |\n|---|---|---:|---|\n", f);
    for (unsigned k = 1; k <= 13; k++) {
        unsigned n, failed;
        requirement(k, &n, &failed);
        fprintf(f, "| R3.%u | %s | %u | %s |\n", k, REQUIREMENTS[k - 1], n,
                !n ? "not run here" : failed ? "**FAIL**" : "pass");
    }

    fputs("\n## HIL runs\n\n| Run | Seeds | Passed | End state | Mean error mm | Peak to peak mm | Worst blower-off ms |\n"
          "|---|---:|---:|---|---:|---:|---:|\n", f);
    for (unsigned i = 0, e; i < n_rows; i = e) { /* one line per name, the worst of its seeds */
        unsigned ok = 0;
        double err = -1.0, p2p = -1.0, off = -1.0;
        for (e = i; e < n_rows && !strcmp(rows[e].name, rows[i].name); e++) {
            ok += rows[e].pass;
            if (rows[e].have_err && rows[e].err > err) err = rows[e].err;
            if (rows[e].have_err && rows[e].p2p > p2p) p2p = rows[e].p2p;
            if (rows[e].have_off && rows[e].off_ms > off) off = rows[e].off_ms;
        }
        fprintf(f, "| %s | %u | %u | %s |", rows[i].name, e - i, ok, rows[e - 1].ran ? rows[e - 1].state : "not run");
        const double v[3] = {err, p2p, off};
        for (int c = 0; c < 3; c++) {
            if (v[c] < 0.0) fputs(" - |", f);
            else fprintf(f, " %.1f |", v[c]);
        }
        fputc('\n', f);
    }

    fputs("\n## Failed\n\n", f);
    unsigned n_failed = 0;
    for (unsigned i = 0; i < n_units; i++)
        if (!units[i].pass) n_failed++, fprintf(f, "- %s: %s\n", units[i].suite, units[i].name);
    for (unsigned i = 0; i < n_rows; i++) {
        if (rows[i].note[0]) n_failed++, fprintf(f, "- %s: %s\n", rows[i].dir, rows[i].note);
        for (unsigned c = 0; c < rows[i].n_checks; c++)
            if (!rows[i].checks[c].pass) n_failed++, fprintf(f, "- %s: %s\n", rows[i].dir, rows[i].checks[c].text);
    }
    if (!firmware_ok) n_failed++, fputs("- ESP32 firmware build\n", f);
    if (!n_failed) fputs("Nothing.\n", f);

    if (n_rows <= 20) {
        fputs("\n## Every check\n", f);
        for (unsigned i = 0; i < n_rows; i++) {
            fprintf(f, "\n**%s** (traces, plot and JSON: `%s/`)\n\n", rows[i].name, rows[i].dir);
            for (unsigned c = 0; c < rows[i].n_checks; c++)
                fprintf(f, "- %s: %s\n", rows[i].checks[c].pass ? "pass" : "**FAIL**", rows[i].checks[c].text);
        }
    }
    if (n_units) {
        fputs("\n## Unit tests\n\n", f);
        for (unsigned i = 0; i < n_units; i++)
            fprintf(f, "- %s: %s, `%s`\n", units[i].pass ? "pass" : "**FAIL**", units[i].suite, units[i].name);
    }
    bool written = fclose(f) == 0;

    char json[512];
    snprintf(json, sizeof json, "%s/report.json", out_dir);
    f = fopen(json, "w");
    if (!f) return false;
    fprintf(f, "{\"suite\":\"%s\",\"commit\":\"%s\",\"uncommitted_changes\":%s,\"system\":\"" SYSTEM "\",\"board\":\"%s\","
               "\"unit_tests\":%u,\"unit_tests_passed\":%u,\"pass\":%s,\"runs\":[",
            suite, commit, dirty[0] ? "true" : "false", board ? "esp32" : "virtual", n_units, ok_units,
            pass ? "true" : "false");
    for (unsigned i = 0; i < n_rows; i++) {
        fprintf(f, "%s\n{\"name\":\"%s\",\"seed\":%lu,\"directory\":\"%s\",\"ran\":%s,\"pass\":%s,\"checks\":[", i ? "," : "",
                rows[i].name, rows[i].seed, rows[i].dir, rows[i].ran ? "true" : "false", rows[i].pass ? "true" : "false");
        for (unsigned c = 0; c < rows[i].n_checks; c++)
            fprintf(f, "%s{\"check\":\"%s\",\"pass\":%s}", c ? "," : "", rows[i].checks[c].text,
                    rows[i].checks[c].pass ? "true" : "false");
        fputs("]}", f);
    }
    fputs("\n]}\n", f);
    written = fclose(f) == 0 && written;
    printf("\n%s: %u of %u HIL runs", pass ? "PASS" : "FAIL", ok_runs, n_rows);
    if (n_units) printf(", %u of %u unit tests", ok_units, n_units);
    printf("\nreport: %s\n", path);
    return pass && written;
}

static int usage(void)
{
    fputs("usage: m3_verify software [--tests DIR] [--firmware] [--pio COMMAND]\n"
          "       m3_verify safety | performance\n"
          "       m3_verify board [--r33 600] [--net-load 100] [--no-game] [--only NAME] [m3_hil's board options]\n"
          "       every suite: [--output-dir DIR]\n", stderr);
    return 2;
}

int main(int argc, char **argv)
{
    if (argc < 2) return usage();
    const char *suite = argv[1], *base = "reports/generated", *tests = NULL, *pio = "pio", *net_load = "100", *r33 = NULL;
    const char *only[16], *pass_on[32];
    unsigned n_only = 0;
    int n_pass_on = 0;
    bool firmware = false, no_game = false, board = !strcmp(suite, "board"), software = !strcmp(suite, "software");
    for (int i = 2; i < argc; i++) {
        const char *k = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (software && !strcmp(k, "--firmware")) { firmware = true; continue; }
        if (board && !strcmp(k, "--no-game")) { no_game = true; continue; }
        if (board && !strcmp(k, "--no-restart") && n_pass_on < 32) { pass_on[n_pass_on++] = k; continue; }
        if (!v) return usage();
        i++;
        if (!strcmp(k, "--output-dir")) base = v;
        else if (software && !strcmp(k, "--tests")) tests = v;
        else if (software && !strcmp(k, "--pio")) pio = v;
        else if (board && !strcmp(k, "--r33")) r33 = v;
        else if (board && !strcmp(k, "--net-load")) net_load = v;
        else if (board && !strcmp(k, "--only") && n_only < 16) only[n_only++] = v;
        else if (board && n_pass_on + 2 <= 32) { pass_on[n_pass_on++] = k; pass_on[n_pass_on++] = v; }
        else return usage();
    }
    char stamp[32];
    time_t t = time(NULL);
    strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", localtime(&t));
    snprintf(out_dir, sizeof out_dir, "%s/verify_%s_%s", base, suite, stamp);
    double started = host_now_s();
    bool firmware_ok = true;

    if (software || !strcmp(suite, "performance")) {
        if (!host_mkdirs(out_dir)) return 2;
        if (firmware) {
            char cmd[512];
            snprintf(cmd, sizeof cmd, "%s run -e esp32 -e esp32_simball", pio);
            fflush(stdout);
            firmware_ok = system(cmd) == 0;
        }
        if (tests) unit_tests(tests);
        for (const case_t *c = software ? SOFTWARE : PERFORMANCE; c->name; c++)
            one_run(c->name, c->argv, count_args(c->argv), 21, true);
    } else if (!strcmp(suite, "safety")) {
        if (!host_mkdirs(out_dir)) return 2;
        for (unsigned i = 0; i < sizeof SAFETY / sizeof SAFETY[0]; i++)
            for (unsigned s = 0; s < SAFETY[i].seeds; s++) {
                const char *av[] = {"--scenario", SAFETY[i].name, "--duration", "16", "--fault-at", "10"};
                one_run(SAFETY[i].name, av, 6, 21u + s, false);
            }
    } else if (board) {
        if (!host_mkdirs(out_dir)) return 2;
        const char *av[64];
        for (const case_t *c = BOARD;; c++) {
            const char *name = c->name ? c->name : "r33_latency";
            bool wanted = c->name ? n_only == 0 : r33 != NULL;
            for (unsigned i = 0; i < n_only; i++) wanted = wanted || !strcmp(only[i], name);
            if (wanted && !(no_game && !strcmp(name, "game"))) {
                const char *r33_argv[12] = {"--scenario", "targets", "--duration", r33 ? r33 : "600", "--max-delay", "0.050",
                                            "--net-load", net_load};
                const char *const *src = c->name ? c->argv : r33_argv;
                int n = 0;
                for (int i = 0; i < count_args(src); i++) av[n++] = src[i];
                av[n++] = "--board";
                for (int i = 0; i < n_pass_on; i++) av[n++] = pass_on[i];
                printf("--- %s\n", name);
                fflush(stdout);
                one_run(name, av, n, 21, true);
                if (run.res.have_diag)
                    printf("      worst latency %.0f us, restarts %u, Wi-Fi delay p99 %.1f ms\n", run.res.lat_max_us,
                           run.link.restarts, run.res.net_p99_ms);
                host_sleep_ms(1000);
            }
            if (!c->name) break;
        }
    } else {
        return usage();
    }
    const char *fw = !firmware ? "not part of this run" : firmware_ok ? "pass" : "FAIL";
    return write_report(suite, board, fw, firmware_ok, host_now_s() - started) ? 0 : 1;
}
