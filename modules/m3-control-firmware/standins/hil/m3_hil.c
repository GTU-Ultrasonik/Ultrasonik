/*
 * m3_hil: one HIL run (R3.13) on the virtual board or on the real ESP32; see hil_run.h.
 *
 *   m3_hil --scenario step                      virtual board
 *   m3_hil --scenario step --board              real board, ports from config/hil_config.json
 *   m3_hil --scenario hold --board --real-m1    real board with the real M1: only heights simulated
 *
 * Failure scenarios: the failure starts at --fault-at (10 s), its cause is cleared 1 s later and
 * the operator sends Reset, then Start, 1 s after that. Measured: time to blowers off and to
 * Fault, the cause in status, Fault kept until Reset, and the recovery to Run.
 *
 * Prints every check on stderr and the result as JSON on stdout; writes the JSON, the CSV traces
 * (10 ms, and every fan_cmd) and an SVG plot to --output-dir. Exit 0: every check passed.
 */
#include <stdio.h>

#include "hil_run.h"

int main(int argc, char **argv)
{
    static hil_run_t run;
    static hil_args_t a;
    char err[256];
    if (!hil_args_parse(&a, argc - 1, (const char *const *)argv + 1, err, sizeof err)) {
        fprintf(stderr, "%s%susage: m3_hil --scenario NAME [options]\n%s", err, err[0] ? "\n" : "", HIL_OPTIONS_HELP);
        return 2;
    }
    if (!hil_run_begin(&run, &a, err, sizeof err)) {
        fprintf(stderr, "m3_hil: %s\n", err);
        return 2;
    }
    const m3_plant_params_t *ball = &run.rig.plant.p;
    fprintf(stderr, "ball: hover speed %.0f rpm, air at hover %.2f m/s, blower lag %.3f s\n",
            (double)m3_plant_hover_rpm(ball), (double)(m3_plant_hover_rpm(ball) * ball->k_air), (double)ball->tau_s);
    while (hil_run_step(&run)) {}
    bool pass = hil_run_finish(&run);
    for (unsigned i = 0; i < run.n_checks; i++)
        fprintf(stderr, "%s  %s\n", run.checks[i].pass ? "PASS" : "FAIL", run.checks[i].text);
    hil_run_write_json(stdout, &run);
    return pass ? 0 : 1;
}
