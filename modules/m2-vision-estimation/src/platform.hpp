// What differs between Linux, macOS and Windows: UDP, serial ports, child programs.
#pragma once
#include <cstdint>
#include <optional>

#include "common.hpp"

namespace m2 {

uint32_t random_session();                    // from the operating system, never 0
int find_camera(const std::string& driver);   // its index, -1 when there is none; V4L2 only
std::string camera_driver(int camera_index);  // "" when unknown
// Writes a setting that OpenCV cannot write for this camera ("auto_gain" or "exposure") straight to
// the driver. Returns the value the driver then has, or nothing when it did not take it. V4L2 only.
std::optional<double> set_camera_control(int camera_index, const std::string& name, double value);

struct Peer {
    uint32_t address = 0;
    uint16_t port = 0;
};

class UdpSocket {
public:
    UdpSocket();                                   // for sending
    UdpSocket(const std::string& host, int port);  // listens; port 0 = any free one
    ~UdpSocket();
    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;

    int port() const;
    bool send(const std::string& data, const std::string& host, int port);
    bool send(const std::string& data, const Peer& peer);
    bool receive(std::string& data, double timeout_s, Peer* from = nullptr);

private:
    intptr_t fd_;
};

class SerialPort {  // 8N1, no flow control
public:
    SerialPort(const std::string& name, int baud);
    ~SerialPort();
    SerialPort(const SerialPort&) = delete;
    SerialPort& operator=(const SerialPort&) = delete;

    bool write(const std::string& data,
               double timeout_s);        // false when it did not all go out in time
    std::string read(double timeout_s);  // what has arrived, maybe nothing

private:
    intptr_t fd_;
};

class Child {  // a program started by this one
public:
    explicit Child(const std::vector<std::string>& command);
    ~Child();
    Child(const Child&) = delete;
    Child& operator=(const Child&) = delete;

    long id() const { return id_; }
    bool running();
    void kill();

private:
    intptr_t handle_ = 0;
    long id_ = 0;
    bool done_ = false;
};

}  // namespace m2
