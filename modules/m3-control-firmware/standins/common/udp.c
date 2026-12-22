#include "udp.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#define FD(s) ((SOCKET)(s)->fd)
typedef int socklen_type;
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#define FD(s) ((s)->fd)
typedef socklen_t socklen_type;
#endif

bool udp_open(udp_sock_t *s, uint16_t port)
{
    memset(s, 0, sizeof *s);
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    SOCKET fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd == INVALID_SOCKET) return false;
    s->fd = (uintptr_t)fd;
    /* Windows reports an ICMP "port unreachable" of an earlier send (the board is still booting)
     * as an error of the next receive: off. */
    BOOL off = FALSE;
    DWORD got = 0;
    WSAIoctl(fd, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &got, NULL, NULL);
#else
    s->fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (s->fd < 0) return false;
#endif
    s->open = true;
    int on = 1;
    setsockopt(FD(s), SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof on);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons(port);
    if (bind(FD(s), (struct sockaddr *)&a, sizeof a) != 0) {
        udp_close(s);
        return false;
    }
    return true;
}

size_t udp_recv(udp_sock_t *s, void *buf, size_t cap, udp_addr_t *from, unsigned wait_ms)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(FD(s), &set);
    struct timeval tv = {(long)(wait_ms / 1000u), (long)(wait_ms % 1000u) * 1000L};
    if (select((int)FD(s) + 1, &set, NULL, NULL, &tv) <= 0) return 0;
    struct sockaddr_in a;
    socklen_type len = sizeof a;
    long n = (long)recvfrom(FD(s), (char *)buf, (int)cap, 0, (struct sockaddr *)&a, &len);
    if (n <= 0) return 0;
    if (from) {
        from->ip = a.sin_addr.s_addr;
        from->port = ntohs(a.sin_port);
    }
    return (size_t)n;
}

bool udp_send(udp_sock_t *s, const udp_addr_t *to, const void *buf, size_t n)
{
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = to->ip;
    a.sin_port = htons(to->port);
    return (long)sendto(FD(s), (const char *)buf, (int)n, 0, (struct sockaddr *)&a, sizeof a) == (long)n;
}

void udp_close(udp_sock_t *s)
{
    if (!s->open) return;
#ifdef _WIN32
    closesocket(FD(s));
#else
    close(s->fd);
#endif
    s->open = false;
}

bool udp_parse_ip(const char *text, uint32_t *ip)
{
    unsigned v[4];
    char rest;
    if (sscanf(text, "%3u.%3u.%3u.%3u%c", &v[0], &v[1], &v[2], &v[3], &rest) != 4) return false;
    uint8_t *b = (uint8_t *)ip;
    for (int i = 0; i < 4; i++) {
        if (v[i] > 255u) return false;
        b[i] = (uint8_t)v[i];
    }
    return true;
}

void udp_format_ip(uint32_t ip, char out[16])
{
    const uint8_t *b = (const uint8_t *)&ip;
    snprintf(out, 16, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}
