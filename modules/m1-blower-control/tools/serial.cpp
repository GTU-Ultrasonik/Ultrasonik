#include "serial.hpp"

#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace m1 {

// DTR and RTS stay off: on an ESP32 dev board they drive reset and the boot mode.

#ifdef _WIN32

SerialPort::SerialPort(const std::string& name, int baud) {
    const std::string path = "\\\\.\\" + name;  // COM10 and above need this prefix
    handle_ = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle_ == INVALID_HANDLE_VALUE)
        throw std::runtime_error("cannot open " + name + " (wrong name, or another program uses it)");
    DCB d = {};
    d.DCBlength = sizeof d;
    GetCommState(handle_, &d);
    d.BaudRate = static_cast<DWORD>(baud);
    d.ByteSize = 8;
    d.Parity = NOPARITY;
    d.StopBits = ONESTOPBIT;
    d.fBinary = TRUE;
    d.fOutxCtsFlow = d.fOutxDsrFlow = d.fOutX = d.fInX = FALSE;
    d.fDtrControl = DTR_CONTROL_DISABLE;
    d.fRtsControl = RTS_CONTROL_DISABLE;
    COMMTIMEOUTS t = {MAXDWORD, 0, 0, 0, 100};  // reads return at once
    if (!SetCommState(handle_, &d) || !SetCommTimeouts(handle_, &t)) {
        CloseHandle(handle_);
        throw std::runtime_error("cannot set up " + name);
    }
    PurgeComm(handle_, PURGE_RXCLEAR);
}

SerialPort::~SerialPort() { CloseHandle(handle_); }

size_t SerialPort::read(uint8_t* out, size_t capacity) {
    DWORD got = 0;
    if (!ReadFile(handle_, out, static_cast<DWORD>(capacity), &got, nullptr))
        throw std::runtime_error("the serial port is gone (cable unplugged?)");
    return got;
}

void SerialPort::write(const uint8_t* data, size_t size) {
    DWORD put = 0;
    if (!WriteFile(handle_, data, static_cast<DWORD>(size), &put, nullptr) || put != size)
        throw std::runtime_error("cannot write to the serial port");
}

#else

namespace {

speed_t speed_of(int baud) {
    switch (baud) {
    case 9600: return B9600;
    case 57600: return B57600;
    case 115200: return B115200;
    case 230400: return B230400;
    default: throw std::runtime_error("baud rate not supported: " + std::to_string(baud));
    }
}

}  // namespace

SerialPort::SerialPort(const std::string& name, int baud) {
    const speed_t speed = speed_of(baud);
    fd_ = open(name.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd_ < 0)
        throw std::runtime_error("cannot open " + name + ": " + std::strerror(errno));
    termios t = {};
    bool ok = tcgetattr(fd_, &t) == 0;
    if (ok) {
        cfmakeraw(&t);
        cfsetispeed(&t, speed);
        cfsetospeed(&t, speed);
        t.c_cflag |= CLOCAL | CREAD;
        t.c_cflag &= ~static_cast<tcflag_t>(CRTSCTS | HUPCL | CSTOPB);
        ok = tcsetattr(fd_, TCSANOW, &t) == 0;
    }
    if (!ok) {
        close(fd_);
        throw std::runtime_error(name + " is not a serial port");
    }
    int lines = TIOCM_DTR | TIOCM_RTS;  // the system switches both on when the port opens: off again, together
    ioctl(fd_, TIOCMBIC, &lines);
    tcflush(fd_, TCIFLUSH);
}

SerialPort::~SerialPort() { close(fd_); }

size_t SerialPort::read(uint8_t* out, size_t capacity) {
    const ssize_t n = ::read(fd_, out, capacity);
    if (n > 0)
        return static_cast<size_t>(n);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        return 0;
    throw std::runtime_error("the serial port is gone (cable unplugged?)");
}

void SerialPort::write(const uint8_t* data, size_t size) {
    while (size > 0) {
        const ssize_t n = ::write(fd_, data, size);
        if (n > 0) {
            data += n;
            size -= static_cast<size_t>(n);
            continue;
        }
        pollfd p = {fd_, POLLOUT, 0};
        const bool wait = n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR);
        if (!wait || poll(&p, 1, 100) <= 0)
            throw std::runtime_error("cannot write to the serial port");
    }
}

#endif

}  // namespace m1
