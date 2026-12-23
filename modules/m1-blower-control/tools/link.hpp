// Talking to the blower controller from the computer: two links with the same interface and a stand-in M3.
//
//   VirtualBoard   the real C core and the simulated blower in this process, in simulated time
//   SerialBoard    a real board on a serial port, in real time: the esp32 build on UART2 through a USB-UART
//                  adapter, or the esp32_simblower build on its USB serial
//
// Frames are encoded and decoded by the firmware's own contract code (src/core/contract).
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "m1_bench.h"
#include "m1_contract.h"
#include "m1_ctrl.h"
#include "m1_limits.h"
#include "serial.hpp"

namespace m1 {

constexpr int RPM_MAX = static_cast<int>(M1_RPM_MAX);
constexpr int POWER_MAX_PM = static_cast<int>(M1_POWER_MAX_PM);

const char* state_name(int state);
const char* fault_name(int fault);  // the fault codes of contract 1.2.0

struct FanState {
    double t_s = 0;  // board time (virtual board) or receive time (serial), seconds
    int rpm = 0, bottom_pm = 0, top_pm = 0, state = 0, fault = 0;
    uint32_t echo_seq = 0;
};

using Bytes = std::vector<uint8_t>;

class Link {
public:
    virtual ~Link() = default;
    // Sends the bytes, lets `ms` milliseconds pass and returns the fan_state messages of that time.
    virtual std::vector<FanState> cycle(const Bytes& data, int ms = 10) = 0;
    // Simulated hardware (CT_SIM_* flags). Returns false when the board has to be told with a sim_ctrl frame.
    virtual bool set_sim(uint8_t flags) = 0;

protected:
    Link() { ct_decoder_init(&decoder_); }
    std::vector<FanState> decode(const uint8_t* data, size_t n, double t_s);

private:
    ct_decoder_t decoder_;
};

class VirtualBoard : public Link {
public:
    // gain: speed error of the simulated blower against the model in the controller
    // paced: slowed down to real time, for the demos
    explicit VirtualBoard(double gain = 1.0, bool paced = false);
    std::vector<FanState> cycle(const Bytes& data, int ms = 10) override;
    bool set_sim(uint8_t flags) override;
    bool outputs_on() const { return bench_->ctrl.out.bottom_enable || bench_->ctrl.out.top_enable; }

private:
    std::unique_ptr<m1_bench_t> bench_;
    bool paced_;
    std::chrono::steady_clock::time_point next_;
};

class SerialBoard : public Link {
public:
    // Opens the port and waits for the first fan_state (the board may just have been reset). Throws
    // std::runtime_error when the port does not open or no controller answers on it.
    explicit SerialBoard(const std::string& port, int baud = 115200, double wait_s = 3.0);
    std::vector<FanState> cycle(const Bytes& data, int ms = 10) override;  // also throws when the board goes quiet
    bool set_sim(uint8_t) override { return false; }

private:
    std::vector<FanState> receive();
    SerialPort port_;
    std::chrono::steady_clock::time_point start_, next_, heard_;
};

// What the stand-in M3 asked for when a fan_state arrived.
struct Command {
    int rpm = 0, top = 0;
    uint8_t flags = 0;
    bool config = false;  // a fan_config was sent, the speed command did not change
};

// Plays M3: its own random session, a new sequence number on every frame, fan_cmd every 10 ms.
class M3Player {
public:
    using OnSample = std::function<void(const Command&, const FanState&)>;

    explicit M3Player(Link& link, OnSample on_sample = {});

    std::vector<FanState> send(int rpm = 0, int top = 0, uint8_t flags = CT_FCMD_ENABLE);
    std::vector<FanState> hold(int rpm, double seconds, int top = 0);
    void silent(double seconds);  // M3 says nothing (link loss)
    bool rearm(double timeout_s = 1.0);
    void config(double kp, double ki, int rate_rpm_s = 20000, int power_limit_pm = POWER_MAX_PM);
    void set_sim(uint8_t flags);  // takes effect with the next frame

    bool have_state() const { return have_state_; }
    const FanState& last() const { return last_; }
    uint32_t seq() const { return seq_; }
    OnSample on_sample;

private:
    Bytes frame(uint8_t type, const uint8_t* payload, uint8_t n);
    std::vector<FanState> step(const Bytes& data, const Command& command);

    Link& link_;
    uint32_t session_, seq_ = 0;
    bool have_state_ = false;
    FanState last_;
    Bytes pending_;
};

int cycles(double seconds);  // how many 10 ms cycles

}  // namespace m1
