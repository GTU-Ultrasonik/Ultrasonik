// The control board of the rig, over its USB cable instead of Wi-Fi.
//
// The rig's firmware (esp32_rig) has no Wi-Fi. It prints what it does as text, and
// scripts/rig/start_rig.sh records that in a log. `m4 board LOG` follows the log and takes the
// board's place in the network: it sends the contract's `status`, so the dashboard, the twin and
// the ghost ball show the real rig. With --port it also passes on the targets of the trajectory
// program and the dashboard's Stop, as the lines that a person would type for the board.
//
// It never starts the motor: that takes the button on the board, next to the rig. The limits that
// protect people and the motor are in the boards; nothing here can change them.
#pragma once
#include <fstream>

#include "programs.hpp"

namespace m4 {

// The state of the board, from the lines it prints.
class BoardText {
public:
    BoardText();
    // Takes one line; `now` is this computer's clock (ms). True when the status has news.
    bool read(const std::string& line, double now);
    // In flight the board prints ten lines a second. Otherwise, and for up to 3 s after the start
    // button, it is silent for a while: nothing changes then but the time.
    bool may_be_silent() const { return !in_flight_lines_; }
    void wait(double now);

    // In flight, and nobody at the rig has taken the target over: with the knob, or for one of the
    // board's own tests.
    bool takes_targets() const { return status.state == "run" && !knob_ && !own_test_; }

    Status status;
    int target_cm = 0;  // the last target that the board has confirmed; 0: it may have moved on
    int stops = 0;      // how often it has said that the motor is off

private:
    void restarted();
    void stopped(const std::string& line);
    void set_clock(double board_ms, double now);

    bool in_flight_lines_ = false, knob_ = false, own_test_ = false;
    double clock_ = 0, heard_ = 0;  // time on the board, and here when it was that (ms)
};

// Reads the lines that another program adds to a file.
class GrowingFile {
public:
    explicit GrowingFile(const fs::path& path);  // throws Error
    std::vector<std::string> new_lines();

private:
    std::ifstream file_;
    std::string begun_;  // a line that has not ended yet
};

class BoardProgram {
public:
    // Without a port ("") nothing is passed on to the board.
    BoardProgram(const Config& config, const fs::path& log, const fs::path& port);
    void run(const std::atomic<bool>& stop);
    int port() const { return socket_.port(); }

private:
    void send_status(double now);
    void answer(const std::string& datagram, double now);
    void reply(const Command& command, const std::string& reason);
    void pass_target_on(double now);
    void pass_stop_on(double now);
    void type(const std::string& words);

    Config config_;
    GrowingFile log_;
    std::ofstream port_;
    BoardText board_;
    UdpSocket socket_;
    double heard_ = -1e9, sent_ = -1e9;  // when the board said something, when a status went out

    int wanted_cm_ = 0;  // the target that M4 wants now; 0: none yet
    int tries_ = 0;      // how often it was typed without an answer
    double typed_ = -1e9;

    std::optional<Command> stop_;  // the dashboard's Stop, until the board has confirmed it
    int stops_before_ = 0;
    double stop_asked_ = 0, stop_typed_ = 0;
};

}  // namespace m4
