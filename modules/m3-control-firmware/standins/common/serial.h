/* Serial port, 115200 8N1, reads return at once (Windows COMx and POSIX /dev/tty*). Opening it
 * leaves DTR and RTS off: on an ESP32 dev board they drive GPIO0 and EN and would reset it. */
#ifndef M3_SERIAL_H
#define M3_SERIAL_H

#include <stdbool.h>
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
    bool open;
} serial_port_t;

bool serial_open(serial_port_t *p, const char *name);
size_t serial_read(serial_port_t *p, void *buf, size_t cap); /* 0: nothing there */
bool serial_write(serial_port_t *p, const void *buf, size_t n);
void serial_set_rts(serial_port_t *p, bool on); /* on: EN low, an ESP32 dev board is held in reset */
void serial_flush_input(serial_port_t *p);
void serial_close(serial_port_t *p);

#ifdef __cplusplus
}
#endif
#endif
