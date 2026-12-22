/* SVG plots of a run's CSV trace, for the reports (any browser opens them). */
#ifndef HIL_PLOT_H
#define HIL_PLOT_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Height (true, measured, board's target, reference) above blower speed, board states shaded. */
bool hil_plot_trace(const char *csv_path, const char *svg_path, const char *title);
/* fan_cmd interval over time with the 12 ms limit (R3.4), from a _fan_timing.csv. */
bool hil_plot_fan_timing(const char *csv_path, const char *svg_path, const char *title);

#ifdef __cplusplus
}
#endif
#endif
