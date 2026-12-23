// Serial port (8N1, no flow control) on Windows, Linux and macOS.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace m1 {

class SerialPort {
public:
    SerialPort(const std::string& name, int baud);  // throws std::runtime_error
    ~SerialPort();
    SerialPort(const SerialPort&) = delete;
    SerialPort& operator=(const SerialPort&) = delete;

    size_t read(uint8_t* out, size_t capacity);    // what has arrived, returns at once; throws when unplugged
    void write(const uint8_t* data, size_t size);  // throws std::runtime_error

private:
#ifdef _WIN32
    void* handle_;
#else
    int fd_;
#endif
};

}  // namespace m1
