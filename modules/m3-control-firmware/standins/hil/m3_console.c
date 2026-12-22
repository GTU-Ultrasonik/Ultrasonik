/*
 * m3_console: talks to the control board over UDP, as M5 would: shows its status, sends commands.
 *
 *   m3_console                            the board's IP is taken from its status
 *   m3_console --board 192.168.137.50     [--board-port 5005] [--listen 5010]
 *
 * The board sends status (30 Hz) to port 5010 (broadcast by default) and takes commands on 5005.
 * One status line is printed per second. Type a command and Enter:
 *
 *   reset | start | stop | mode hold|wave|game | set <param> <value> | quit
 *
 * Every command gets an ack with ok or REFUSED and the reason. For the first board test
 * (esp32_simball: the simulated ball flies after reset and start) and to watch the board's
 * diagnostics (lat_max_us, over5ms, lost) during R3.3.
 */
#ifndef _WIN32
#define _DEFAULT_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "console_cmd.h"
#include "hil_op.h"
#include "udp.h"

/* ---- typed lines: read by a thread, one waiting line at a time, so that receiving never stops */
static char line_buf[128];

#ifdef _WIN32
#include <windows.h>
static HANDLE line_ready, line_taken;
static DWORD WINAPI reader(LPVOID arg)
{
    (void)arg;
    for (;;) {
        bool got = fgets(line_buf, sizeof line_buf, stdin) != NULL;
        if (!got) strcpy(line_buf, "quit");
        ReleaseSemaphore(line_ready, 1, NULL);
        if (!got) return 0;
        WaitForSingleObject(line_taken, INFINITE);
    }
}
static void reader_start(void)
{
    line_ready = CreateSemaphoreA(NULL, 0, 1, NULL);
    line_taken = CreateSemaphoreA(NULL, 0, 1, NULL);
    CreateThread(NULL, 0, reader, NULL, 0, NULL);
}
static bool line_poll(void) { return WaitForSingleObject(line_ready, 0) == WAIT_OBJECT_0; }
static void line_done(void) { ReleaseSemaphore(line_taken, 1, NULL); }
static uint32_t now_ms(void) { return GetTickCount(); }
#else
#include <pthread.h>
#include <semaphore.h>
#include <time.h>
static sem_t line_ready, line_taken;
static void *reader(void *arg)
{
    (void)arg;
    for (;;) {
        bool got = fgets(line_buf, sizeof line_buf, stdin) != NULL;
        if (!got) strcpy(line_buf, "quit");
        sem_post(&line_ready);
        if (!got) return NULL;
        sem_wait(&line_taken);
    }
}
static void reader_start(void)
{
    pthread_t t;
    sem_init(&line_ready, 0, 0);
    sem_init(&line_taken, 0, 0);
    if (!pthread_create(&t, NULL, reader, NULL)) pthread_detach(t);
}
static bool line_poll(void) { return sem_trywait(&line_ready) == 0; }
static void line_done(void) { sem_post(&line_taken); }
static uint32_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
#endif

int main(int argc, char **argv)
{
    udp_addr_t board = {0, 5005};
    bool have_board = false;
    int listen = 5010;
    for (int i = 1; i < argc; i += 2) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (v && !strcmp(argv[i], "--board") && udp_parse_ip(v, &board.ip)) have_board = true;
        else if (v && !strcmp(argv[i], "--board-port") && atoi(v) > 0) board.port = (uint16_t)atoi(v);
        else if (v && !strcmp(argv[i], "--listen") && atoi(v) > 0) listen = atoi(v);
        else {
            fputs("usage: m3_console [--board IP] [--board-port 5005] [--listen 5010]\n" CONSOLE_HELP "\n", stderr);
            return 2;
        }
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    udp_sock_t sock;
    if (!udp_open(&sock, (uint16_t)listen)) {
        fprintf(stderr, "m3_console: cannot listen on UDP %d (is the gateway or another console open?)\n", listen);
        return 1;
    }
    printf("listening on UDP %d; waiting for the board's status ...\n", listen);
    reader_start();

    static char msg[2048], last[2048], text[512];
    size_t last_n = 0;
    uint32_t session = hil_new_session(), request_id = 0, start = now_ms(), last_print = start;
    unsigned n_status = 0, quiet_s = 0;
    for (;;) {
        udp_addr_t from;
        size_t n = udp_recv(&sock, msg, sizeof msg - 1, &from, 50);
        if (n) {
            char type[16] = "";
            msg[n] = '\0';
            hil_json_str(msg, n, "type", type, sizeof type);
            if (!strcmp(type, "status")) {
                n_status++;
                memcpy(last, msg, n + 1);
                last_n = n;
                if (!have_board) {
                    have_board = true;
                    board.ip = from.ip;
                    char ip[16];
                    udp_format_ip(board.ip, ip);
                    printf("board found at %s\n", ip);
                }
            } else if (!strcmp(type, "ack")) {
                console_ack_line(msg, n, text, sizeof text);
                puts(text);
            }
        }
        uint32_t now = now_ms();
        if (now - last_print >= 1000u) {
            if (n_status) {
                console_status_line(last, last_n, n_status, text, sizeof text);
                puts(text);
                quiet_s = 0;
            } else if (++quiet_s % 5u == 0) {
                puts(last_n ? "  no status for 5 s: is the board still on?"
                            : "  no status yet: is the board on the same Wi-Fi, and is UDP 5010 allowed by the firewall?");
            }
            last_print = now;
            n_status = 0;
        }
        if (!line_poll()) continue;
        line_buf[strcspn(line_buf, "\r\n")] = '\0';
        if (!strcmp(line_buf, "quit") || !strcmp(line_buf, "exit")) break;
        if (line_buf[0]) {
            size_t k = console_command(line_buf, session, now - start, request_id + 1u, text, sizeof text);
            if (!k) puts(CONSOLE_HELP);
            else if (!have_board) puts("  board not found yet; wait for its status or pass --board");
            else {
                request_id++;
                if (!udp_send(&sock, &board, text, k)) puts("  could not send the command");
            }
        }
        line_done();
    }
    udp_close(&sock);
    return 0;
}
