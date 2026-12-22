#ifndef _WIN32
#define _DEFAULT_SOURCE
#endif
#include "serial.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>

bool serial_open(serial_port_t *p, const char *name)
{
    char path[64];
    memset(p, 0, sizeof *p);
    snprintf(path, sizeof path, "\\\\.\\%s", name); /* COM10 and above need this prefix */
    HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DCB d;
    memset(&d, 0, sizeof d);
    d.DCBlength = sizeof d;
    GetCommState(h, &d);
    d.BaudRate = CBR_115200;
    d.ByteSize = 8;
    d.Parity = NOPARITY;
    d.StopBits = ONESTOPBIT;
    d.fBinary = TRUE;
    d.fOutxCtsFlow = d.fOutxDsrFlow = d.fOutX = d.fInX = FALSE;
    d.fDtrControl = DTR_CONTROL_DISABLE;
    d.fRtsControl = RTS_CONTROL_DISABLE;
    COMMTIMEOUTS t = {MAXDWORD, 0, 0, 0, 100}; /* reads return at once */
    if (!SetCommState(h, &d) || !SetCommTimeouts(h, &t)) {
        CloseHandle(h);
        return false;
    }
    p->h = h;
    p->open = true;
    return true;
}

size_t serial_read(serial_port_t *p, void *buf, size_t cap)
{
    DWORD got = 0;
    return ReadFile((HANDLE)p->h, buf, (DWORD)cap, &got, NULL) ? got : 0;
}

bool serial_write(serial_port_t *p, const void *buf, size_t n)
{
    DWORD put = 0;
    return WriteFile((HANDLE)p->h, buf, (DWORD)n, &put, NULL) && put == n;
}

void serial_set_rts(serial_port_t *p, bool on) { EscapeCommFunction((HANDLE)p->h, on ? SETRTS : CLRRTS); }
void serial_flush_input(serial_port_t *p) { PurgeComm((HANDLE)p->h, PURGE_RXCLEAR); }

void serial_close(serial_port_t *p)
{
    if (p->open) CloseHandle((HANDLE)p->h);
    p->open = false;
}
#else
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

bool serial_open(serial_port_t *p, const char *name)
{
    memset(p, 0, sizeof *p);
    p->fd = open(name, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (p->fd < 0) return false;
    struct termios t;
    if (tcgetattr(p->fd, &t) != 0) {
        close(p->fd);
        return false;
    }
    cfmakeraw(&t);
    cfsetispeed(&t, B115200);
    cfsetospeed(&t, B115200);
    t.c_cflag |= CLOCAL | CREAD;
    t.c_cflag &= (tcflag_t)~(CRTSCTS | HUPCL);
    tcsetattr(p->fd, TCSANOW, &t);
    int lines = TIOCM_DTR | TIOCM_RTS; /* Linux sets both on open: off again, together */
    ioctl(p->fd, TIOCMBIC, &lines);
    p->open = true;
    return true;
}

size_t serial_read(serial_port_t *p, void *buf, size_t cap)
{
    ssize_t n = read(p->fd, buf, cap);
    return n > 0 ? (size_t)n : 0;
}

bool serial_write(serial_port_t *p, const void *buf, size_t n)
{
    return write(p->fd, buf, n) == (ssize_t)n; /* frames are far smaller than the driver's buffer */
}

void serial_set_rts(serial_port_t *p, bool on)
{
    int rts = TIOCM_RTS;
    ioctl(p->fd, on ? TIOCMBIS : TIOCMBIC, &rts);
}
void serial_flush_input(serial_port_t *p) { tcflush(p->fd, TCIFLUSH); }

void serial_close(serial_port_t *p)
{
    if (p->open) close(p->fd);
    p->open = false;
}
#endif
