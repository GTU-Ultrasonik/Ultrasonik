#ifndef _WIN32
#define _DEFAULT_SOURCE
#endif
#include "host.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <mmsystem.h>

double host_now_s(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

void host_sleep_ms(unsigned ms)
{
    static bool fine;
    if (!fine) { /* Sleep(1) takes up to 16 ms otherwise */
        timeBeginPeriod(1);
        fine = true;
    }
    Sleep(ms);
}
#define MKDIR(p) _mkdir(p)

static CRITICAL_SECTION the_lock;
static bool have_lock; /* made by the first caller, before a second thread exists */
static void make_lock(void)
{
    if (!have_lock) InitializeCriticalSection(&the_lock);
    have_lock = true;
}
void host_lock(void)
{
    make_lock();
    EnterCriticalSection(&the_lock);
}
void host_unlock(void) { LeaveCriticalSection(&the_lock); }
static struct {
    void (*fn)(void *);
    void *arg;
} job;
static DWORD WINAPI entry(LPVOID p)
{
    void (*fn)(void *) = job.fn;
    void *arg = job.arg;
    SetEvent((HANDLE)p);
    fn(arg);
    return 0;
}
bool host_thread_start(void (*fn)(void *), void *arg)
{
    make_lock();
    HANDLE taken = CreateEventA(NULL, FALSE, FALSE, NULL);
    job.fn = fn;
    job.arg = arg;
    HANDLE t = CreateThread(NULL, 0, entry, taken, 0, NULL);
    if (t) {
        WaitForSingleObject(taken, INFINITE);
        CloseHandle(t);
    }
    CloseHandle(taken);
    return t != NULL;
}
#else
#include <time.h>

double host_now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

void host_sleep_ms(unsigned ms)
{
    struct timespec t = {(time_t)(ms / 1000u), (long)(ms % 1000u) * 1000000L};
    nanosleep(&t, NULL);
}
#define MKDIR(p) mkdir(p, 0777)

#include <pthread.h>
#include <stdlib.h>
static pthread_mutex_t the_lock = PTHREAD_MUTEX_INITIALIZER;
void host_lock(void) { pthread_mutex_lock(&the_lock); }
void host_unlock(void) { pthread_mutex_unlock(&the_lock); }
typedef struct {
    void (*fn)(void *);
    void *arg;
} job_t;
static void *entry(void *p)
{
    job_t j = *(job_t *)p;
    free(p);
    j.fn(j.arg);
    return NULL;
}
bool host_thread_start(void (*fn)(void *), void *arg)
{
    pthread_t t;
    job_t *j = malloc(sizeof *j);
    if (!j) return false;
    j->fn = fn;
    j->arg = arg;
    if (pthread_create(&t, NULL, entry, j)) {
        free(j);
        return false;
    }
    pthread_detach(t);
    return true;
}
#endif

bool host_mkdirs(const char *path)
{
    char p[512];
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof p) return false;
    memcpy(p, path, n + 1);
    for (size_t i = 1; i < n; i++)
        if (p[i] == '/' || p[i] == '\\') {
            char c = p[i];
            p[i] = '\0';
            MKDIR(p);
            p[i] = c;
        }
    MKDIR(p);
    struct stat st;
    return stat(p, &st) == 0 && (st.st_mode & S_IFDIR);
}
