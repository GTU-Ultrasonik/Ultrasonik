/* Serial port; see serial.h. */
#ifndef _WIN32
#define _DEFAULT_SOURCE
#endif
#include "serial.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>

int serial_open(serial_port *p, const char *name, long baud)
{
    char path[64];
    snprintf(path, sizeof path, "\\\\.\\%s", name); /* COM10 and above need this prefix */
    HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    p->open = 0;
    if (h == INVALID_HANDLE_VALUE) return -1;
    DCB dcb;
    memset(&dcb, 0, sizeof dcb);
    dcb.DCBlength = sizeof dcb;
    GetCommState(h, &dcb);
    dcb.BaudRate = (DWORD)baud;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fDtrControl = DTR_CONTROL_DISABLE; /* do not reset the ESP32 */
    dcb.fRtsControl = RTS_CONTROL_DISABLE;
    SetCommState(h, &dcb);
    COMMTIMEOUTS t = {MAXDWORD, 0, 0, 0, 100}; /* reads return at once */
    SetCommTimeouts(h, &t);
    p->h = h;
    p->open = 1;
    return 0;
}

long serial_read(serial_port *p, void *buf, size_t n)
{
    DWORD got = 0;
    if (!ReadFile((HANDLE)p->h, buf, (DWORD)n, &got, NULL)) return -1;
    return (long)got;
}

long serial_write(serial_port *p, const void *buf, size_t n)
{
    DWORD put = 0;
    if (!WriteFile((HANDLE)p->h, buf, (DWORD)n, &put, NULL)) return -1;
    return (long)put;
}

void serial_close(serial_port *p)
{
    if (p->open) CloseHandle((HANDLE)p->h);
    p->open = 0;
}
#else
#include <errno.h>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

int serial_open(serial_port *p, const char *name, long baud)
{
    p->open = 0;
    p->fd = open(name, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (p->fd < 0) return -1;
    struct termios t;
    tcgetattr(p->fd, &t);
    cfmakeraw(&t);
    speed_t sp = baud == 115200 ? B115200 : baud == 57600 ? B57600 : B9600;
    cfsetispeed(&t, sp);
    cfsetospeed(&t, sp);
    t.c_cflag |= CLOCAL | CREAD;
    t.c_cflag &= (tcflag_t)~(CRTSCTS);
    tcsetattr(p->fd, TCSANOW, &t);
    p->open = 1;
    return 0;
}

long serial_read(serial_port *p, void *buf, size_t n)
{
    ssize_t r = read(p->fd, buf, n);
    if (r < 0) return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
    return (long)r;
}

long serial_write(serial_port *p, const void *buf, size_t n)
{
    ssize_t r = write(p->fd, buf, n);
    return r < 0 ? ((errno == EAGAIN) ? 0 : -1) : (long)r;
}

void serial_close(serial_port *p)
{
    if (p->open) close(p->fd);
    p->open = 0;
}
#endif
