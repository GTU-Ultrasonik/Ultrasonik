// The two programs that run during a session.
//
//  - TrajectoryProgram: takes `command`, answers with `ack`, sends `target_points` at 30 Hz;
//  - ModelProgram:      takes `status`, sends `model_height` (the ghost ball).
//
// Both run on their own clock (ms since their start) and never stop for an error: it is logged and
// the next message is handled.
#pragma once
#include <atomic>
#include <chrono>

#include "ghost.hpp"
#include "net.hpp"

namespace m4 {

using Clock = std::chrono::steady_clock;

// Carries out one command. A refused one leaves the setting as it is and names the value in force.
Decision carry_out(Trajectory& trajectory, double now_s, const Command& command);

class TrajectoryProgram {
public:
    explicit TrajectoryProgram(const Config& config);
    void run(const std::atomic<bool>& stop);
    int port() const { return socket_.port(); }
    int accepted = 0, refused = 0, sent = 0;

private:
    void send_targets(long long t_ms);
    void answer(const std::string& datagram, const std::string& sender, double now_s);

    Config config_;
    bool model_found_ = false;
    Model model_;
    Trajectory trajectory_;
    UdpSocket socket_;
    long long session_ = new_session_id();
    Command last_command_;  // a repeated one is answered again, not carried out again
    Decision last_decision_;
    // Where target_points go: the configured address, or with "auto" the address the board's
    // status comes from ("" until the first one).
    std::string board_host_;
};

class ModelProgram {
public:
    explicit ModelProgram(const Config& config);
    void run(const std::atomic<bool>& stop);
    int port() const { return socket_.port(); }
    int received = 0, sent = 0;

private:
    Config config_;
    bool model_found_ = false;
    GhostBall ghost_;
    UdpSocket socket_;
    long long session_ = new_session_id();
};

}  // namespace m4
