/*
 * Small event loop and platform layer (Windows and POSIX), C99.
 *
 * One thread, one poll() call per iteration: sockets register a callback, timers are kept
 * in a short array and the loop sleeps exactly until the earliest timer or socket event,
 * so nothing wakes up just to check (no 5 ms polling). Used by the gateway, the mock
 * modules, dev_stack and the terminal tools.
 *
 * Windows: Winsock2 + WSAPoll; the loop asks for a 1 ms system timer (timeBeginPeriod)
 * while it runs, otherwise waits round to ~15.6 ms.
 */
#ifndef EV_H
#define EV_H

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601 /* Windows 7+: WSAPoll, inet_pton */
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET ev_sock;
#define EV_BADSOCK INVALID_SOCKET
#else
#include <poll.h>
typedef int ev_sock;
#define EV_BADSOCK (-1)
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define EV_READ 1
#define EV_WRITE 2
#define EV_ERROR 4

/* ---- platform ---- */
void ev_platform_init(void);     /* sockets, 1 ms timer, Ctrl+C handler */
void ev_platform_shutdown(void);
int ev_stop_requested(void);     /* set by Ctrl+C / SIGTERM */
void ev_request_stop(void);
double ev_now_ms(void);          /* monotonic, ms, microsecond resolution */
void ev_sleep_ms(double ms);
uint32_t ev_random32(void);      /* seeded from time and process: session ids */
void ev_local_time(char *out, size_t cap); /* "YYYY-MM-DDTHH:MM:SS" */
int ev_mkdirs(const char *path); /* mkdir -p; returns 0 on success */
int ev_file_exists(const char *path);

/* ---- sockets (all non-blocking) ---- */
ev_sock ev_udp_open(const char *bind_host, uint16_t port, uint16_t *bound_port, int rcvbuf_bytes);
ev_sock ev_tcp_listen(const char *host, uint16_t port, uint16_t *bound_port);
ev_sock ev_tcp_accept(ev_sock listener, char *peer, size_t peer_cap);
ev_sock ev_tcp_connect(const char *host, uint16_t port, int timeout_ms); /* connected or EV_BADSOCK */
void ev_close(ev_sock s);
/* > 0 bytes, 0 = would block, -1 = closed/error */
long ev_recv(ev_sock s, void *buf, size_t n);
long ev_send(ev_sock s, const void *buf, size_t n);
/* UDP; host is "a.b.c.d" (or a name, resolved once and cached) */
long ev_recvfrom(ev_sock s, void *buf, size_t n, char *host, size_t host_cap, uint16_t *port);
int ev_sendto(ev_sock s, const void *buf, size_t n, const char *host, uint16_t port);

/* ---- loop ---- */
typedef void (*ev_io_cb)(void *ud, ev_sock s, int events);
typedef void (*ev_timer_cb)(void *ud);

typedef struct {
    double due;   /* ev_now_ms() time; < 0 = not armed */
    ev_timer_cb cb;
    void *ud;
} ev_timer;

#define EV_MAX_WATCH 256
#define EV_MAX_TIMERS 64

typedef struct {
    ev_sock sock[EV_MAX_WATCH];
    int events[EV_MAX_WATCH];
    ev_io_cb cb[EV_MAX_WATCH];
    void *ud[EV_MAX_WATCH];
    int n;
    ev_timer *timers[EV_MAX_TIMERS];
    int nt;
    long iterations;
} ev_loop;

void ev_loop_init(ev_loop *l);
int ev_watch(ev_loop *l, ev_sock s, int events, ev_io_cb cb, void *ud);
void ev_watch_events(ev_loop *l, ev_sock s, int events);
void ev_unwatch(ev_loop *l, ev_sock s);
void ev_timer_add(ev_loop *l, ev_timer *t, ev_timer_cb cb, void *ud);
void ev_timer_arm(ev_timer *t, double due_ms);
void ev_timer_stop(ev_timer *t);
void ev_timer_remove(ev_loop *l, ev_timer *t);
/* Runs one iteration: waits for sockets until the earliest timer (at most max_wait_ms),
 * then runs due timers and socket callbacks. */
void ev_run_once(ev_loop *l, double max_wait_ms);

#ifdef __cplusplus
}
#endif
#endif
