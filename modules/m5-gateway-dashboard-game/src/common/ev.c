/* Event loop and platform layer; see ev.h. */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#endif
#include "ev.h"

#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <windows.h>
#include <mmsystem.h>
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "winmm.lib")
#endif
typedef WSAPOLLFD ev_pollfd;
#define ev_poll WSAPoll
#define EV_WOULDBLOCK (WSAGetLastError() == WSAEWOULDBLOCK)
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
typedef struct pollfd ev_pollfd;
#define ev_poll poll
#define EV_WOULDBLOCK (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
#endif

static volatile sig_atomic_t g_stop;

int ev_stop_requested(void) { return g_stop != 0; }
void ev_request_stop(void) { g_stop = 1; }

#ifdef _WIN32
static BOOL WINAPI ctrl_handler(DWORD type)
{
    (void)type;
    g_stop = 1;
    return TRUE;
}
static LARGE_INTEGER g_freq;
static int g_timer_1ms;
#else
static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}
#endif

void ev_platform_init(void)
{
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    QueryPerformanceFrequency(&g_freq);
    g_timer_1ms = timeBeginPeriod(1) == 0; /* TIMERR_NOERROR */
    SetConsoleCtrlHandler(ctrl_handler, TRUE);
    SetConsoleOutputCP(65001); /* UTF-8 output (arrows in labels) */
#else
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN); /* a browser that disappears must not kill the gateway */
#endif
}

void ev_platform_shutdown(void)
{
#ifdef _WIN32
    if (g_timer_1ms) timeEndPeriod(1);
    g_timer_1ms = 0;
    WSACleanup();
#endif
}

double ev_now_ms(void)
{
#ifdef _WIN32
    LARGE_INTEGER c;
    if (!g_freq.QuadPart) QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)g_freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
#endif
}

void ev_sleep_ms(double ms)
{
    if (ms <= 0) return;
#ifdef _WIN32
    Sleep((DWORD)(ms + 0.5));
#else
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000.0);
    ts.tv_nsec = (long)((ms - (double)ts.tv_sec * 1000.0) * 1e6);
    nanosleep(&ts, NULL);
#endif
}

uint32_t ev_random32(void)
{
    static uint64_t s;
    if (!s) {
        s = (uint64_t)time(NULL) ^ ((uint64_t)(ev_now_ms() * 1000.0) << 20);
#ifdef _WIN32
        s ^= (uint64_t)GetCurrentProcessId() << 40;
#else
        s ^= (uint64_t)getpid() << 40;
#endif
        s |= 1;
    }
    /* xorshift64* */
    s ^= s >> 12;
    s ^= s << 25;
    s ^= s >> 27;
    return (uint32_t)((s * 2685821657736338717ull) >> 32);
}

void ev_local_time(char *out, size_t cap)
{
    time_t t = time(NULL);
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    strftime(out, cap, "%Y-%m-%dT%H:%M:%S", &tmv);
}

int ev_file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

int ev_mkdirs(const char *path)
{
    char tmp[1024];
    size_t n = strlen(path);
    if (n >= sizeof tmp) return -1;
    memcpy(tmp, path, n + 1);
    for (size_t i = 1; i <= n; i++) {
        if (tmp[i] == '/' || tmp[i] == '\\' || tmp[i] == '\0') {
            char c = tmp[i];
            tmp[i] = '\0';
            if (!(i == 2 && tmp[1] == ':')) {
#ifdef _WIN32
                _mkdir(tmp);
#else
                mkdir(tmp, 0755);
#endif
            }
            tmp[i] = c;
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- sockets */

static int set_nonblock(ev_sock s)
{
#ifdef _WIN32
    u_long one = 1;
    return ioctlsocket(s, FIONBIO, &one);
#else
    int fl = fcntl(s, F_GETFL, 0);
    return fcntl(s, F_SETFL, fl | O_NONBLOCK);
#endif
}

static int resolve(const char *host, uint16_t port, struct sockaddr_in *sa)
{
    memset(sa, 0, sizeof *sa);
    sa->sin_family = AF_INET;
    sa->sin_port = htons(port);
    if (!host || !*host || strcmp(host, "0.0.0.0") == 0) {
        sa->sin_addr.s_addr = htonl(INADDR_ANY);
        return 0;
    }
    if (strcmp(host, "localhost") == 0) host = "127.0.0.1";
    if (inet_pton(AF_INET, host, &sa->sin_addr) == 1) return 0;
    /* a name: resolved through the system (cached by the caller's use of the result) */
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) return -1;
    sa->sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    freeaddrinfo(res);
    return 0;
}

void ev_close(ev_sock s)
{
    if (s == EV_BADSOCK) return;
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

static uint16_t bound_port_of(ev_sock s)
{
    struct sockaddr_in sa;
    socklen_t len = sizeof sa;
    if (getsockname(s, (struct sockaddr *)&sa, &len) != 0) return 0;
    return ntohs(sa.sin_port);
}

ev_sock ev_udp_open(const char *bind_host, uint16_t port, uint16_t *bound_port, int rcvbuf_bytes)
{
    ev_sock s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == EV_BADSOCK) return EV_BADSOCK;
    if (rcvbuf_bytes > 0) setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char *)&rcvbuf_bytes, sizeof rcvbuf_bytes);
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&one, sizeof one);
#ifdef _WIN32
    /* without this a UDP socket reports "connection reset" after sending to a closed port */
    DWORD off = 0, ret = 0;
    WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12), &off, sizeof off, NULL, 0, &ret, NULL, NULL);
#endif
    struct sockaddr_in sa;
    if (resolve(bind_host, port, &sa) != 0 || bind(s, (struct sockaddr *)&sa, sizeof sa) != 0) {
        ev_close(s);
        return EV_BADSOCK;
    }
    set_nonblock(s);
    if (bound_port) *bound_port = bound_port_of(s);
    return s;
}

ev_sock ev_tcp_listen(const char *host, uint16_t port, uint16_t *bound_port)
{
    ev_sock s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == EV_BADSOCK) return EV_BADSOCK;
    int one = 1;
#ifndef _WIN32
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one); /* restart without waiting */
#else
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&one, sizeof one);
#endif
    struct sockaddr_in sa;
    if (resolve(host, port, &sa) != 0 || bind(s, (struct sockaddr *)&sa, sizeof sa) != 0 || listen(s, 64) != 0) {
        ev_close(s);
        return EV_BADSOCK;
    }
    set_nonblock(s);
    if (bound_port) *bound_port = bound_port_of(s);
    return s;
}

ev_sock ev_tcp_accept(ev_sock listener, char *peer, size_t peer_cap)
{
    struct sockaddr_in sa;
    socklen_t len = sizeof sa;
    ev_sock c = accept(listener, (struct sockaddr *)&sa, &len);
    if (c == EV_BADSOCK) return EV_BADSOCK;
    set_nonblock(c);
    int one = 1;
    setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one); /* small frames go out at once */
    if (peer && peer_cap) inet_ntop(AF_INET, &sa.sin_addr, peer, (socklen_t)peer_cap);
    return c;
}

ev_sock ev_tcp_connect(const char *host, uint16_t port, int timeout_ms)
{
    struct sockaddr_in sa;
    if (resolve(host, port, &sa) != 0) return EV_BADSOCK;
    ev_sock s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == EV_BADSOCK) return EV_BADSOCK;
    set_nonblock(s);
    int r = connect(s, (struct sockaddr *)&sa, sizeof sa);
    if (r != 0) {
        ev_pollfd p;
        p.fd = s;
        p.events = POLLOUT;
        p.revents = 0;
        if (ev_poll(&p, 1, timeout_ms) != 1 || !(p.revents & POLLOUT) || (p.revents & (POLLERR | POLLHUP))) {
            ev_close(s);
            return EV_BADSOCK;
        }
        int err = 0;
        socklen_t el = sizeof err;
        getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&err, &el);
        if (err) {
            ev_close(s);
            return EV_BADSOCK;
        }
    }
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
    return s;
}

long ev_recv(ev_sock s, void *buf, size_t n)
{
    long r = (long)recv(s, (char *)buf, (int)n, 0);
    if (r > 0) return r;
    if (r == 0) return -1;
    return EV_WOULDBLOCK ? 0 : -1;
}

long ev_send(ev_sock s, const void *buf, size_t n)
{
#if defined(MSG_NOSIGNAL)
    long r = (long)send(s, (const char *)buf, (int)n, MSG_NOSIGNAL);
#else
    long r = (long)send(s, (const char *)buf, (int)n, 0);
#endif
    if (r >= 0) return r;
    return EV_WOULDBLOCK ? 0 : -1;
}

long ev_recvfrom(ev_sock s, void *buf, size_t n, char *host, size_t host_cap, uint16_t *port)
{
    struct sockaddr_in sa;
    socklen_t len = sizeof sa;
    long r = (long)recvfrom(s, (char *)buf, (int)n, 0, (struct sockaddr *)&sa, &len);
    if (r < 0) return EV_WOULDBLOCK ? -2 : -1; /* -2: nothing to read */
    if (host && host_cap) inet_ntop(AF_INET, &sa.sin_addr, host, (socklen_t)host_cap);
    if (port) *port = ntohs(sa.sin_port);
    return r;
}

int ev_sendto(ev_sock s, const void *buf, size_t n, const char *host, uint16_t port)
{
    /* cache the last resolved destination: commands go to the same few addresses */
    static char last_host[64];
    static struct sockaddr_in last_sa;
    static int have;
    struct sockaddr_in sa;
    if (have && strcmp(last_host, host) == 0) {
        sa = last_sa;
        sa.sin_port = htons(port);
    } else {
        if (resolve(host, port, &sa) != 0) return -1;
        if (strlen(host) < sizeof last_host) {
            strcpy(last_host, host);
            last_sa = sa;
            have = 1;
        }
    }
    long r = (long)sendto(s, (const char *)buf, (int)n, 0, (struct sockaddr *)&sa, sizeof sa);
    return r == (long)n ? 0 : -1;
}

/* ---------------------------------------------------------------- loop */

void ev_loop_init(ev_loop *l) { memset(l, 0, sizeof *l); }

int ev_watch(ev_loop *l, ev_sock s, int events, ev_io_cb cb, void *ud)
{
    if (l->n >= EV_MAX_WATCH) return -1;
    l->sock[l->n] = s;
    l->events[l->n] = events;
    l->cb[l->n] = cb;
    l->ud[l->n] = ud;
    l->n++;
    return 0;
}

void ev_watch_events(ev_loop *l, ev_sock s, int events)
{
    for (int k = 0; k < l->n; k++)
        if (l->sock[k] == s) l->events[k] = events;
}

void ev_unwatch(ev_loop *l, ev_sock s)
{
    for (int k = 0; k < l->n; k++) {
        if (l->sock[k] != s) continue;
        l->n--;
        l->sock[k] = l->sock[l->n];
        l->events[k] = l->events[l->n];
        l->cb[k] = l->cb[l->n];
        l->ud[k] = l->ud[l->n];
        return;
    }
}

void ev_timer_add(ev_loop *l, ev_timer *t, ev_timer_cb cb, void *ud)
{
    t->due = -1;
    t->cb = cb;
    t->ud = ud;
    if (l->nt < EV_MAX_TIMERS) l->timers[l->nt++] = t;
}

void ev_timer_arm(ev_timer *t, double due_ms) { t->due = due_ms; }
void ev_timer_stop(ev_timer *t) { t->due = -1; }

void ev_timer_remove(ev_loop *l, ev_timer *t)
{
    for (int k = 0; k < l->nt; k++)
        if (l->timers[k] == t) {
            l->timers[k] = l->timers[--l->nt];
            return;
        }
}

void ev_run_once(ev_loop *l, double max_wait_ms)
{
    double now = ev_now_ms();
    double wait = max_wait_ms;
    for (int k = 0; k < l->nt; k++) {
        ev_timer *t = l->timers[k];
        if (t->due >= 0 && t->due - now < wait) wait = t->due - now;
    }
    if (wait < 0) wait = 0;
    ev_pollfd pf[EV_MAX_WATCH];
    int n = l->n;
    for (int k = 0; k < n; k++) {
        pf[k].fd = l->sock[k];
        pf[k].events = (short)(((l->events[k] & EV_READ) ? POLLIN : 0) | ((l->events[k] & EV_WRITE) ? POLLOUT : 0));
        pf[k].revents = 0;
    }
    /* round up so we never wake just before a timer is due */
    int timeout = (int)(wait + 0.999);
    int r;
    if (n > 0) {
#ifdef _WIN32
        /* WSAPoll's timeout follows the old 15.6 ms system tick even with timeBeginPeriod(1),
         * so a timer could fire up to ~15 ms late (replay timing, R5.6). Wait coarsely while
         * more than one tick is left, then in 1 ms sleeps (which do follow timeBeginPeriod),
         * checking the sockets between them. */
        double deadline = now + wait;
        r = ev_poll(pf, (unsigned)n, timeout > 20 ? timeout - 18 : 0);
        while (r == 0) {
            double left = deadline - ev_now_ms();
            if (left <= 0) break;
            if (left > 20) r = ev_poll(pf, (unsigned)n, (int)left - 18);
            else {
                Sleep(1);
                r = ev_poll(pf, (unsigned)n, 0);
            }
        }
#else
        r = ev_poll(pf, (unsigned)n, timeout);
#endif
    } else {
        ev_sleep_ms(wait);
        r = 0;
    }
    l->iterations++;
    /* timers first (in due order is not needed: each is independent) */
    now = ev_now_ms();
    for (int k = 0; k < l->nt; k++) {
        ev_timer *t = l->timers[k];
        if (t->due >= 0 && t->due <= now + 0.05) {
            t->due = -1;
            t->cb(t->ud);
        }
    }
    if (r <= 0) return;
    /* copy: callbacks may add or remove watches */
    ev_sock socks[EV_MAX_WATCH];
    int evs[EV_MAX_WATCH];
    int cnt = 0;
    for (int k = 0; k < n; k++) {
        if (!pf[k].revents) continue;
        int e = 0;
        if (pf[k].revents & (POLLIN | POLLHUP)) e |= EV_READ;
        if (pf[k].revents & POLLOUT) e |= EV_WRITE;
        if (pf[k].revents & (POLLERR | POLLNVAL)) e |= EV_ERROR | EV_READ;
        socks[cnt] = pf[k].fd;
        evs[cnt++] = e;
    }
    for (int k = 0; k < cnt; k++) {
        for (int q = 0; q < l->n; q++) {
            if (l->sock[q] == socks[k]) {
                l->cb[q](l->ud[q], socks[k], evs[k]);
                break;
            }
        }
    }
}
