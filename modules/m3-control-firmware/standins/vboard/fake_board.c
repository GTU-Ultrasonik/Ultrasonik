/*
 * m3_fake_board (Linux): the virtual board in real time behind three pseudo serial ports and UDP,
 * so m3_hil --board, m3_verify board, m3_panel and m3_console run without hardware.
 *
 *   m3_fake_board [board UDP port 5005] [status port 5010]
 *
 * It prints the options for the HIL tools and runs until it is stopped. A pseudo port has no EN
 * line, so the tools need --no-restart; one start of this program is one power-up.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include "host.h"
#include "udp.h"
#include "vboard_core.h"

static int open_pty(char *name, size_t cap)
{
    int fd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0 || grantpt(fd) || unlockpt(fd) || ptsname_r(fd, name, cap)) return -1;
    int keep = open(name, O_RDWR | O_NOCTTY); /* held open: no hang-up between two tool runs */
    struct termios t;
    if (keep < 0 || tcgetattr(keep, &t)) return -1;
    cfmakeraw(&t);
    tcsetattr(keep, TCSANOW, &t);
    return fd;
}

int main(int argc, char **argv)
{
    static vb_t b;
    char name[3][64];
    int fd[3];
    udp_sock_t sock;
    udp_addr_t to = {0, (uint16_t)(argc > 2 ? atoi(argv[2]) : 5010)};
    int port = argc > 1 ? atoi(argv[1]) : 5005;
    udp_parse_ip("127.0.0.1", &to.ip);
    for (int i = 0; i < 3; i++)
        if ((fd[i] = open_pty(name[i], sizeof name[i])) < 0) return perror("pseudo terminal"), 1;
    if (!udp_open(&sock, (uint16_t)port)) return perror("UDP"), 1;
    printf("--board --no-restart --height-port %s --m1-port %s --game-port %s --listen %u\n", name[0], name[1], name[2],
           to.port);
    fflush(stdout);
    vb_init(&b, 500.0f);
    double t0 = host_now_s(), next_game_in = 0.0;
    for (;;) {
        uint8_t buf[2048];
        ssize_t n;
        host_sleep_ms(1);
        uint32_t now = (uint32_t)((host_now_s() - t0) * 1000.0);
        udp_addr_t from;
        for (size_t k; (k = udp_recv(&sock, buf, sizeof buf, &from, 0)) > 0;) vb_rx_udp(&b, (const char *)buf, k, now);
        if ((n = read(fd[0], buf, sizeof buf)) > 0) vb_rx_usb(&b, buf, (size_t)n, now);
        if ((n = read(fd[1], buf, sizeof buf)) > 0) vb_rx_m1(&b, buf, (size_t)n, now);
        if ((n = read(fd[2], buf, sizeof buf)) > 0) vb_rx_game(&b, buf, (size_t)n, now);
        vb_tick(&b, now);
        if (b.serial_len && write(fd[1], b.serial, b.serial_len) < 0) {} /* nobody reads: dropped, as on a wire */
        if (now / 1000.0 >= next_game_in) {
            next_game_in = now / 1000.0 + 0.033;
            size_t k = vb_game_in(&b, now, buf);
            if (write(fd[2], buf, k) < 0) {}
        }
        size_t start = 0;
        for (size_t i = 0; i < b.udp_len; i++)
            if (b.udp[i] == '\n') {
                udp_send(&sock, &to, b.udp + start, i - start);
                start = i + 1;
            }
        vb_clear_out(&b);
    }
}
