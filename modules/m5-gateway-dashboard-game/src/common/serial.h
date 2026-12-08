/* Serial port, 115200 8N1, non-blocking reads (Windows COMx and POSIX /dev/tty*). */
#ifndef SERIAL_H
#define SERIAL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
#ifdef _WIN32
    void *h;
#else
    int fd;
#endif
    int open;
} serial_port;

int serial_open(serial_port *p, const char *name, long baud); /* 0 on success */
long serial_read(serial_port *p, void *buf, size_t n);         /* bytes read, 0 = none, -1 error */
long serial_write(serial_port *p, const void *buf, size_t n);
void serial_close(serial_port *p);

#ifdef __cplusplus
}
#endif
#endif
