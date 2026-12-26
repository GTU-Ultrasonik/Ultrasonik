#include "platform.hpp"

#include <cstring>
#include <random>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/videodev2.h>
#endif
#endif

namespace m2 {

uint32_t random_session() {
    std::random_device device;
    const uint32_t id = device();
    return id ? id : 1;
}

std::string camera_driver(int camera_index) {
#ifdef __linux__
    const int fd = ::open(format("/dev/video%d", camera_index).c_str(), O_RDWR);
    if (fd < 0)
        return "";
    v4l2_capability about{};
    const bool ok = ::ioctl(fd, VIDIOC_QUERYCAP, &about) == 0;
    ::close(fd);
    return ok ? reinterpret_cast<const char*>(about.driver) : "";
#else
    (void)camera_index;
    return "";
#endif
}

int find_camera(const std::string& driver) {
    for (int i = 0; i < 16; ++i)
        if (camera_driver(i) == driver)
            return i;
    return -1;
}

std::optional<double> set_camera_control(int camera_index, const std::string& name, double value) {
#ifdef __linux__
    const int fd = ::open(format("/dev/video%d", camera_index).c_str(), O_RDWR);
    if (fd < 0)
        return std::nullopt;
    v4l2_control control{};
    // OpenCV writes EXPOSURE_ABSOLUTE, which only UVC cameras have; the PS3 Eye has EXPOSURE.
    control.id = name == "exposure" ? V4L2_CID_EXPOSURE : V4L2_CID_AUTOGAIN;
    control.value = static_cast<int>(std::lround(value));
    const bool ok =
        ::ioctl(fd, VIDIOC_S_CTRL, &control) == 0 && ::ioctl(fd, VIDIOC_G_CTRL, &control) == 0;
    ::close(fd);
    return ok ? std::optional<double>(control.value) : std::nullopt;
#else
    (void)camera_index;
    (void)name;
    (void)value;
    return std::nullopt;
#endif
}

// --- UDP -----------------------------------------------------------------------------------------

namespace {

#ifdef _WIN32
struct Winsock {
    Winsock() {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
    }
} winsock;
void close_socket(intptr_t fd) {
    closesocket(static_cast<SOCKET>(fd));
}
#else
void close_socket(intptr_t fd) {
    ::close(static_cast<int>(fd));
}
#endif

sockaddr_in address_of(const std::string& host, int port) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<uint16_t>(port));
    if (inet_pton(AF_INET, host.c_str(), &a.sin_addr) == 1)
        return a;
    addrinfo want{}, *found = nullptr;
    want.ai_family = AF_INET;
    if (getaddrinfo(host.c_str(), nullptr, &want, &found) != 0 || !found)
        throw Error("unknown host '" + host + "'");
    a.sin_addr = reinterpret_cast<sockaddr_in*>(found->ai_addr)->sin_addr;
    freeaddrinfo(found);
    return a;
}

}  // namespace

UdpSocket::UdpSocket() : fd_(static_cast<intptr_t>(::socket(AF_INET, SOCK_DGRAM, 0))) {
    if (fd_ < 0)
        throw Error("no UDP socket");
}

UdpSocket::UdpSocket(const std::string& host, int port) : UdpSocket() {
    const sockaddr_in a = address_of(host, port);
#ifdef _WIN32
    const int bad =
        ::bind(static_cast<SOCKET>(fd_), reinterpret_cast<const sockaddr*>(&a), sizeof a);
#else
    const int bad = ::bind(static_cast<int>(fd_), reinterpret_cast<const sockaddr*>(&a), sizeof a);
#endif
    if (bad)  // the destructor runs: the first constructor has finished
        throw Error(format("UDP port %d is in use; is another m2 still running?", port));
}

UdpSocket::~UdpSocket() {
    close_socket(fd_);
}

int UdpSocket::port() const {
    sockaddr_in a{};
    socklen_t size = sizeof a;
#ifdef _WIN32
    getsockname(static_cast<SOCKET>(fd_), reinterpret_cast<sockaddr*>(&a), &size);
#else
    getsockname(static_cast<int>(fd_), reinterpret_cast<sockaddr*>(&a), &size);
#endif
    return ntohs(a.sin_port);
}

bool UdpSocket::send(const std::string& data, const std::string& host, int port) {
    const sockaddr_in a = address_of(host, port);
    return send(data, Peer{a.sin_addr.s_addr, a.sin_port});
}

bool UdpSocket::send(const std::string& data, const Peer& peer) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = peer.address;
    a.sin_port = peer.port;
#ifdef _WIN32
    return ::sendto(static_cast<SOCKET>(fd_), data.data(), static_cast<int>(data.size()), 0,
                    reinterpret_cast<sockaddr*>(&a), sizeof a) == static_cast<int>(data.size());
#else
    return ::sendto(static_cast<int>(fd_), data.data(), data.size(), 0,
                    reinterpret_cast<sockaddr*>(&a), sizeof a) == static_cast<ssize_t>(data.size());
#endif
}

bool UdpSocket::receive(std::string& data, double timeout_s, Peer* from) {
    char buffer[4096];
    sockaddr_in a{};
    socklen_t size = sizeof a;
    const int wait_ms = static_cast<int>(std::ceil(timeout_s * 1000));
#ifdef _WIN32
    WSAPOLLFD p{static_cast<SOCKET>(fd_), POLLIN, 0};
    if (WSAPoll(&p, 1, wait_ms) <= 0)
        return false;
    const int n = ::recvfrom(static_cast<SOCKET>(fd_), buffer, sizeof buffer, 0,
                             reinterpret_cast<sockaddr*>(&a), &size);
#else
    pollfd p{static_cast<int>(fd_), POLLIN, 0};
    if (::poll(&p, 1, wait_ms) <= 0)
        return false;
    const ssize_t n = ::recvfrom(static_cast<int>(fd_), buffer, sizeof buffer, 0,
                                 reinterpret_cast<sockaddr*>(&a), &size);
#endif
    if (n < 0)
        return false;
    data.assign(buffer, static_cast<size_t>(n));
    if (from)
        *from = {static_cast<uint32_t>(a.sin_addr.s_addr), a.sin_port};
    return true;
}

// --- Serial port and child programs, Windows -----------------------------------------------------

#ifdef _WIN32

SerialPort::SerialPort(const std::string& name, int baud) {
    HANDLE h = CreateFileA(("\\\\.\\" + name).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        throw Error("cannot open serial port " + name);
    DCB dcb{};
    dcb.DCBlength = sizeof dcb;
    GetCommState(h, &dcb);
    dcb.BaudRate = static_cast<DWORD>(baud);
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fDtrControl = DTR_CONTROL_DISABLE;  // they would restart an ESP32 board
    dcb.fRtsControl = RTS_CONTROL_DISABLE;
    dcb.fOutxCtsFlow = dcb.fOutxDsrFlow = dcb.fOutX = dcb.fInX = FALSE;
    SetCommState(h, &dcb);
    fd_ = reinterpret_cast<intptr_t>(h);
}

SerialPort::~SerialPort() {
    CloseHandle(reinterpret_cast<HANDLE>(fd_));
}

bool SerialPort::write(const std::string& data, double timeout_s) {
    COMMTIMEOUTS t{MAXDWORD, 0, 0, 0, static_cast<DWORD>(timeout_s * 1000)};
    SetCommTimeouts(reinterpret_cast<HANDLE>(fd_), &t);
    DWORD done = 0;
    WriteFile(reinterpret_cast<HANDLE>(fd_), data.data(), static_cast<DWORD>(data.size()), &done,
              nullptr);
    return done == data.size();
}

std::string SerialPort::read(double timeout_s) {
    COMMTIMEOUTS t{MAXDWORD, MAXDWORD, static_cast<DWORD>(timeout_s * 1000) + 1, 0, 0};
    SetCommTimeouts(reinterpret_cast<HANDLE>(fd_), &t);
    char buffer[512];
    DWORD n = 0;
    ReadFile(reinterpret_cast<HANDLE>(fd_), buffer, sizeof buffer, &n, nullptr);
    return std::string(buffer, n);
}

Child::Child(const std::vector<std::string>& command) {
    std::string line;
    for (const std::string& part : command)
        line += (line.empty() ? "\"" : " \"") + part + "\"";
    STARTUPINFOA start{};
    start.cb = sizeof start;
    PROCESS_INFORMATION info{};
    if (!CreateProcessA(nullptr, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &start,
                        &info))
        throw Error("cannot start " + command.at(0));
    CloseHandle(info.hThread);
    handle_ = reinterpret_cast<intptr_t>(info.hProcess);
    id_ = static_cast<long>(info.dwProcessId);
}

bool Child::running() {
    if (!done_)
        done_ = WaitForSingleObject(reinterpret_cast<HANDLE>(handle_), 0) == WAIT_OBJECT_0;
    return !done_;
}

void Child::kill() {
    if (running()) {
        TerminateProcess(reinterpret_cast<HANDLE>(handle_), 1);
        WaitForSingleObject(reinterpret_cast<HANDLE>(handle_), 2000);
    }
}

Child::~Child() {
    kill();
    CloseHandle(reinterpret_cast<HANDLE>(handle_));
}

// --- Serial port and child programs, Linux and macOS ---------------------------------------------

#else

SerialPort::SerialPort(const std::string& name, int baud) {
    const int fd = ::open(name.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0)
        throw Error("cannot open serial port " + name + ": " + std::strerror(errno));
    const speed_t speed = baud == 9600     ? B9600
                          : baud == 57600  ? B57600
                          : baud == 115200 ? B115200
                                           : 0;
    termios t{};
    if (!speed || tcgetattr(fd, &t) != 0) {
        ::close(fd);
        throw Error(speed ? name + " is not a serial port"
                          : format("baud rate %d is not supported", baud));
    }
    cfmakeraw(&t);
    t.c_cflag |= CLOCAL | CREAD;
    t.c_cflag &= ~static_cast<tcflag_t>(CSTOPB | CRTSCTS | HUPCL);
    cfsetispeed(&t, speed);
    cfsetospeed(&t, speed);
    tcsetattr(fd, TCSANOW, &t);
    // On an ESP32 board DTR and RTS drive GPIO0 and EN. The system sets both when the port is
    // opened: take them off again together, or M3's board restarts whenever M2 starts.
    int lines = TIOCM_DTR | TIOCM_RTS;
    ::ioctl(fd, TIOCMBIC, &lines);  // fails on a pseudo terminal, which has no such lines
    fd_ = fd;
}

SerialPort::~SerialPort() {
    ::close(static_cast<int>(fd_));
}

bool SerialPort::write(const std::string& data, double timeout_s) {
    const double end = now_s() + timeout_s;
    size_t done = 0;
    while (done < data.size()) {
        const ssize_t n = ::write(static_cast<int>(fd_), data.data() + done, data.size() - done);
        if (n > 0) {
            done += static_cast<size_t>(n);
            continue;
        }
        const double left = end - now_s();
        pollfd p{static_cast<int>(fd_), POLLOUT, 0};
        if (left <= 0 || (n < 0 && errno != EAGAIN && errno != EINTR) ||
            ::poll(&p, 1, static_cast<int>(std::ceil(left * 1000))) <= 0)
            return false;
    }
    return true;
}

std::string SerialPort::read(double timeout_s) {
    pollfd p{static_cast<int>(fd_), POLLIN, 0};
    char buffer[512];
    if (::poll(&p, 1, static_cast<int>(std::ceil(timeout_s * 1000))) <= 0)
        return "";
    const ssize_t n = ::read(static_cast<int>(fd_), buffer, sizeof buffer);
    return std::string(buffer, static_cast<size_t>(n > 0 ? n : 0));
}

Child::Child(const std::vector<std::string>& command) {
    std::vector<char*> args;
    for (const std::string& part : command)
        args.push_back(const_cast<char*>(part.c_str()));
    args.push_back(nullptr);
    const pid_t pid = ::fork();
    if (pid < 0)
        throw Error("cannot start " + command.at(0));
    if (pid == 0) {
        ::execvp(args[0], args.data());
        ::_exit(127);
    }
    id_ = pid;
}

bool Child::running() {
    if (!done_)
        done_ = ::waitpid(static_cast<pid_t>(id_), nullptr, WNOHANG) != 0;
    return !done_;
}

void Child::kill() {
    if (!running())
        return;
    ::kill(static_cast<pid_t>(id_), SIGTERM);
    for (int i = 0; i < 40 && running(); ++i)
        sleep_until(now_s() + 0.05);
    if (running()) {
        ::kill(static_cast<pid_t>(id_), SIGKILL);
        ::waitpid(static_cast<pid_t>(id_), nullptr, 0);
        done_ = true;
    }
}

Child::~Child() {
    kill();
}

#endif

}  // namespace m2
