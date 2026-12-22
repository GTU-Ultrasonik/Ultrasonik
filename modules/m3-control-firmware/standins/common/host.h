/* Clock, sleep and folders of the computer the tools run on. */
#ifndef M3_HOST_H
#define M3_HOST_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

double host_now_s(void);            /* monotonic */
void host_sleep_ms(unsigned ms);    /* 1 ms resolution, also on Windows */
bool host_mkdirs(const char *path); /* with its parents; true when it exists afterwards */

/* A thread that runs until its function returns, and one lock (the live panel needs no more). */
bool host_thread_start(void (*fn)(void *), void *arg);
void host_lock(void);
void host_unlock(void);

#ifdef __cplusplus
}
#endif
#endif
