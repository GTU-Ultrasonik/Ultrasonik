/* UDP socket for the computer-side tools (Windows and POSIX). */
#ifndef M3_UDP_H
#define M3_UDP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
#ifdef _WIN32
    uintptr_t fd;
#else
    int fd;
#endif
    bool open;
} udp_sock_t;

typedef struct {
    uint32_t ip;   /* network byte order */
    uint16_t port; /* host byte order */
} udp_addr_t;

bool udp_open(udp_sock_t *s, uint16_t port); /* listens on every interface */
/* Waits up to wait_ms for a datagram; bytes received, 0 when there is none. */
size_t udp_recv(udp_sock_t *s, void *buf, size_t cap, udp_addr_t *from, unsigned wait_ms);
bool udp_send(udp_sock_t *s, const udp_addr_t *to, const void *buf, size_t n);
void udp_close(udp_sock_t *s);

bool udp_parse_ip(const char *text, uint32_t *ip); /* "192.168.137.50" */
void udp_format_ip(uint32_t ip, char out[16]);

#ifdef __cplusplus
}
#endif
#endif
