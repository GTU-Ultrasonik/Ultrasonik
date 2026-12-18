// The few operating-system calls the tests need to play the gateway and to start the twin.
#pragma once
#include <cstdio>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#define popen _popen
#define pclose _pclose
#define MSG_NOSIGNAL 0
#else
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

inline void tcp_close(long long handle) {
#ifdef _WIN32
    closesocket(handle);
#else
    close(static_cast<int>(handle));
#endif
}

inline long long tcp_listen(int port) {
    long long handle = static_cast<long long>(socket(AF_INET, SOCK_STREAM, 0));
    int on = 1;
    setsockopt(handle, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof on);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<unsigned short>(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(handle, reinterpret_cast<sockaddr*>(&address), sizeof address);
    listen(handle, 1);
    return handle;
}

inline bool tcp_wait(long long handle, int ms) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(handle, &set);
    timeval wait{};
    wait.tv_sec = ms / 1000;
    wait.tv_usec = ms % 1000 * 1000;
    return select(static_cast<int>(handle) + 1, &set, nullptr, nullptr, &wait) > 0;
}

inline long long tcp_accept(long long listener, int ms) {
    return tcp_wait(listener, ms) ? static_cast<long long>(accept(listener, nullptr, nullptr)) : -1;
}

inline std::string tcp_read(long long handle) {
    char block[4096];
    auto size = recv(handle, block, sizeof block, 0);
    return std::string(block, size > 0 ? static_cast<size_t>(size) : 0);
}

inline void tcp_write(long long handle, const std::string& bytes) {
    send(handle, bytes.data(), static_cast<int>(bytes.size()), MSG_NOSIGNAL);
}

inline std::string output_of(const std::string& command) {
#ifdef _WIN32
    FILE* pipe =
        popen(("\"" + command + "\"").c_str(), "r");  // cmd.exe takes the outer quotes away
#else
    FILE* pipe = popen(command.c_str(), "r");
#endif
    std::string out;
    char block[512];
    while (pipe && std::fgets(block, sizeof block, pipe))
        out += block;
    if (pipe)
        pclose(pipe);
    return out;
}
