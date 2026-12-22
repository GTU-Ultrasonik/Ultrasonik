// Network for Windows and Linux: UDP for the messages between modules, and a WebSocket that only
// listens, for the twin's live data.
#pragma once
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace m4 {

class UdpSocket {
public:
    UdpSocket(const std::string& host, int port);  // port 0: any free port; throws Error
    ~UdpSocket();
    UdpSocket(const UdpSocket&) = delete;

    int port() const { return port_; }
    void send(const std::string& datagram, const std::string& host, int port);
    // Waits up to wait_ms for a datagram; false when none came. `sender` gets the address it came
    // from, e.g. "192.168.1.40".
    bool receive(std::string& datagram, double wait_ms, std::string* sender = nullptr);

private:
    long long handle_;
    int port_;
    bool send_failed_ = false;
};

long long new_session_id();  // random, 32 bits

// Connection to the gateway, e.g. ws://127.0.0.1:8080/ws. It runs in its own thread and connects
// again by itself when it is lost. It ends while nobody takes the messages, as on a phone in a
// pocket: the gateway then sees that this viewer is gone. There is no way to send anything through
// it: the twin only watches.
class LiveLink {
public:
    explicit LiveLink(const std::string& url);  // throws Error when the address makes no sense
    ~LiveLink();

    std::vector<std::string> take();  // the messages that arrived since the last call
    bool connected() const { return connected_; }

protected:
    std::mutex mutex_;
    std::string leaving_;  // frames to send

private:
    void run();
    void listen(long long handle);
    bool is_used();

    std::string host_, port_, path_;
    std::atomic<bool> stop_{false}, connected_{false};
    std::vector<std::string> arrived_;
    std::chrono::steady_clock::time_point taken_ = std::chrono::steady_clock::now();
    std::thread thread_;
};

// The same connection for the phone app, which steers the ball.
class ControlLink : public LiveLink {
public:
    using LiveLink::LiveLink;
    // Shorter than 126 bytes. Without a connection it is dropped: an old command must not move the
    // ball later.
    void send(const std::string& message);
};

}  // namespace m4
