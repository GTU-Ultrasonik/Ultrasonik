/*
 * Minimal test helper for the C test programs (no framework, no allocation).
 *
 *   UT_CASE("R5.1 frames encode to the vector bytes") { ...; UT_CHECK(cond); ... }
 *   return ut_summary("contract");
 *
 * Each failed check prints file:line and the condition; every case prints PASS/FAIL so
 * the report generator can read the output. ut_metric() records a measured value with its
 * limit, which the M5 report shows next to the requirement.
 */
#ifndef UC_TEST_H
#define UC_TEST_H

#include <stdio.h>
#include <string.h>

static int ut_checks, ut_failed, ut_case_failed, ut_cases, ut_cases_failed;
static const char *ut_case_name;

static void ut_end_case(void)
{
    if (!ut_case_name) return;
    printf("%s  %s\n", ut_case_failed ? "FAIL" : "PASS", ut_case_name);
    ut_cases++;
    if (ut_case_failed) ut_cases_failed++;
    ut_case_name = NULL;
    fflush(stdout);
}

static int ut_begin_case(const char *name)
{
    ut_end_case();
    ut_case_name = name;
    ut_case_failed = 0;
    return 1;
}

/* for (once) so a case is a block: UT_CASE("name") { ... } */
#define UT_CASE(name) for (int ut_once_ = ut_begin_case(name); ut_once_; ut_once_ = 0)

#define UT_CHECK(cond)                                                                                     \
    do {                                                                                                   \
        ut_checks++;                                                                                       \
        if (!(cond)) {                                                                                     \
            ut_failed++;                                                                                   \
            ut_case_failed = 1;                                                                            \
            printf("    check failed %s:%d: %s\n", __FILE__, __LINE__, #cond);                             \
        }                                                                                                  \
    } while (0)

#define UT_CHECKF(cond, ...)                                                                               \
    do {                                                                                                   \
        ut_checks++;                                                                                       \
        if (!(cond)) {                                                                                     \
            ut_failed++;                                                                                   \
            ut_case_failed = 1;                                                                            \
            printf("    check failed %s:%d: %s: ", __FILE__, __LINE__, #cond);                             \
            printf(__VA_ARGS__);                                                                           \
            printf("\n");                                                                                  \
        }                                                                                                  \
    } while (0)

/* METRIC <req> <name> <value> <op> <limit> <unit>   (read by the report generator) */
static void ut_metric(const char *req, const char *name, double value, const char *op, double limit,
                      const char *unit)
{
    printf("METRIC %s %s %.6g %s %.6g %s\n", req, name, value, op, limit, unit);
}

static int ut_summary(const char *suite)
{
    ut_end_case();
    printf("%s: %d cases, %d failed; %d checks, %d failed\n", suite, ut_cases, ut_cases_failed, ut_checks,
           ut_failed);
    return ut_failed ? 1 : 0;
}

#endif
