#include "net.hpp"

#include <chrono>
#include <random>
#include <utility>

#include "config.hpp"
#include "messages.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mmsystem.h>
#define MSG_NOSIGNAL 0
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#define closesocket close
#endif

namespace m4 {

// --- UDP -----------------------------------------------------------------------------------------

namespace {

// Windows only: sockets must be switched on, and the 1 ms timer makes waiting precise.
void start_network() {
#ifdef _WIN32
    static const int started = [] {
        WSADATA data;
        timeBeginPeriod(1);
        return WSAStartup(MAKEWORD(2, 2), &data);
    }();
    (void)started;
#endif
}

bool wait_for(long long handle, double wait_ms, bool to_write = false) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(handle, &set);
    long us = static_cast<long>(std::max(wait_ms, 0.0) * 1000);
    timeval wait{};
    wait.tv_sec = us / 1000000;
    wait.tv_usec = us % 1000000;
    return select(static_cast<int>(handle) + 1, to_write ? nullptr : &set,
                  to_write ? &set : nullptr, nullptr, &wait) > 0;
}

sockaddr_in address_of(const std::string& host, int port) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<unsigned short>(port));
    if (inet_pton(AF_INET, host.c_str(), &address.sin_addr) != 1)
        throw Error("not an IPv4 address: " + host);
    return address;
}

}  // namespace

UdpSocket::UdpSocket(const std::string& host, int port) {
    start_network();
    sockaddr_in address = address_of(host, port);
    handle_ = static_cast<long long>(socket(AF_INET, SOCK_DGRAM, 0));
    if (bind(handle_, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0) {
        closesocket(handle_);
        throw Error(format("cannot listen on %s:%d (is another program using the port?)",
                           host.c_str(), port));
    }
    socklen_t size = sizeof address;
    getsockname(handle_, reinterpret_cast<sockaddr*>(&address), &size);
    port_ = ntohs(address.sin_port);
}

UdpSocket::~UdpSocket() {
    closesocket(handle_);
}

void UdpSocket::send(const std::string& datagram, const std::string& host, int port) {
    sockaddr_in to = address_of(host, port);
    bool failed = sendto(handle_, datagram.data(), static_cast<int>(datagram.size()), 0,
                         reinterpret_cast<sockaddr*>(&to), sizeof to) < 0;
    if (failed && !send_failed_)
        log("WARNING", format("cannot send to %s:%d", host.c_str(), port));
    send_failed_ = failed;  // reported once, not 30 times a second
}

bool UdpSocket::receive(std::string& datagram, double wait_ms, std::string* sender) {
    if (!wait_for(handle_, wait_ms))
        return false;
    datagram.resize(MAX_DATAGRAM);
    sockaddr_in from{};
    socklen_t from_size = sizeof from;
    auto size = recvfrom(handle_, datagram.data(), static_cast<int>(datagram.size()), 0,
                         reinterpret_cast<sockaddr*>(&from), &from_size);
    if (size < 0)
        return false;
    datagram.resize(static_cast<size_t>(size));
    if (sender) {
        char text[INET_ADDRSTRLEN] = "";
        inet_ntop(AF_INET, &from.sin_addr, text, sizeof text);
        *sender = text;
    }
    return true;
}

long long new_session_id() {
    return std::random_device{}();
}

// --- WebSocket -----------------------------------------------------------------------------------

namespace {

// Opens a TCP connection within a second; -1 when it fails.
long long connect_to(const std::string& host, const std::string& port) {
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &found) != 0)
        return -1;
    auto handle = static_cast<long long>(socket(AF_INET, SOCK_STREAM, 0));
#ifdef _WIN32
    u_long on = 1;
    ioctlsocket(handle, FIONBIO, &on);
#else
    fcntl(static_cast<int>(handle), F_SETFL, O_NONBLOCK);
#endif
    connect(handle, found->ai_addr, static_cast<int>(found->ai_addrlen));
    freeaddrinfo(found);
    int error = 1;
    socklen_t size = sizeof error;
    if (wait_for(handle, 1000, true))
        getsockopt(handle, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size);
    if (error == 0)
        return handle;
    closesocket(handle);
    return -1;
}

// A WebSocket frame with up to 125 bytes of content. The protocol wants a mask from this side; a
// mask of zeros leaves the content as it is.
std::string frame_of(int kind, const std::string& content) {
    return std::string{char(0x80 | kind), char(0x80 | content.size()), 0, 0, 0, 0} + content;
}

}  // namespace

LiveLink::LiveLink(const std::string& url) {
    const size_t slash = url.find('/', 5), colon = url.find(':', 5);
    if (url.rfind("ws://", 0) != 0 || url.size() < 6)
        throw Error("the live address must look like ws://HOST:PORT/PATH");
    const std::string place = url.substr(5, slash == std::string::npos ? slash : slash - 5);
    const bool has_port = colon != std::string::npos && colon < 5 + place.size();
    host_ = has_port ? url.substr(5, colon - 5) : place;
    port_ = has_port ? place.substr(colon - 4) : "80";
    path_ = slash == std::string::npos ? "/" : url.substr(slash);
    start_network();
    thread_ = std::thread([this] { run(); });
}

LiveLink::~LiveLink() {
    stop_ = true;
    thread_.join();
}

std::vector<std::string> LiveLink::take() {
    std::lock_guard<std::mutex> lock(mutex_);
    taken_ = std::chrono::steady_clock::now();
    return std::exchange(arrived_, {});
}

bool LiveLink::is_used() {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::chrono::steady_clock::now() - taken_ < std::chrono::seconds(5);
}

void LiveLink::run() {
    while (!stop_) {
        long long handle = is_used() ? connect_to(host_, port_) : -1;
        if (handle >= 0) {
            listen(handle);
            closesocket(handle);
        }
        connected_ = false;
        for (int i = 0; i < 5 && !stop_; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

// Asks for a WebSocket and reads messages until the connection ends.
void LiveLink::listen(long long handle) {
    const std::string request =
        "GET " + path_ + " HTTP/1.1\r\nHost: " + host_ + ":" + port_ +
        "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
        "Sec-WebSocket-Key: dWx0cmFzb25payBtNCB0dw==\r\nSec-WebSocket-Version: 13\r\n\r\n";
    if (send(handle, request.data(), static_cast<int>(request.size()), MSG_NOSIGNAL) < 0)
        return;

    std::string in, message;  // bytes not read yet; the message being put together
    char block[16384];
    leaving_.clear();
    // The gateway asks "are you there?" every 5 s; a longer silence means that the Wi-Fi is gone.
    auto heard = std::chrono::steady_clock::now();
    while (!stop_ && is_used() &&
           std::chrono::steady_clock::now() - heard < std::chrono::seconds(7)) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!leaving_.empty())
                ::send(handle, leaving_.data(), static_cast<int>(leaving_.size()), MSG_NOSIGNAL);
            leaving_.clear();
        }
        if (!wait_for(handle, 20))
            continue;
        auto size = recv(handle, block, sizeof block, 0);
        if (size <= 0)
            return;
        heard = std::chrono::steady_clock::now();
        in.append(block, static_cast<size_t>(size));
        if (!connected_) {  // the gateway's answer to the request comes first
            size_t end = in.find("\r\n\r\n");
            if (end == std::string::npos)
                continue;
            if (in.compare(0, 12, "HTTP/1.1 101") != 0)
                return;
            in.erase(0, end + 4);
            connected_ = true;
        }
        // Frame: flags and kind (1 byte), length (1, 3 or 9 bytes), content.
        while (in.size() >= 2) {
            auto byte = [&](size_t i) {
                return static_cast<unsigned char>(in[i]);
            };
            const int kind = byte(0) & 15;
            size_t length = byte(1) & 127, head = 2;
            if (length >= 126) {
                head = length == 126 ? 4 : 10;
                if (in.size() < head)
                    break;
                length = 0;
                for (size_t i = 2; i < head; ++i)
                    length = length << 8 | byte(i);
            }
            if (in.size() < head + length)
                break;
            const std::string content = in.substr(head, length);
            const bool last = byte(0) & 128;
            in.erase(0, head + length);
            if (kind == 8)
                return;  // the gateway closes
            // "Are you there?": the protocol asks for the same content back.
            if (kind == 9 && length < 126) {
                const std::string pong = frame_of(10, content);
                send(handle, pong.data(), static_cast<int>(pong.size()), MSG_NOSIGNAL);
            }
            if (kind > 2)
                continue;
            message += content;
            if (!last)
                continue;
            std::lock_guard<std::mutex> lock(mutex_);
            arrived_.push_back(std::exchange(message, {}));
        }
    }
}

void ControlLink::send(const std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (connected())
        leaving_ += frame_of(1, message);
}

}  // namespace m4
