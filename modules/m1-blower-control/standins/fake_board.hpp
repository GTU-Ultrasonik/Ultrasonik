// The virtual board behind a pseudo serial port, in real time: tests the tools' serial link without a board.
// Linux and macOS only (Windows has no pseudo serial ports).
#pragma once

#ifndef _WIN32

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <termios.h>
#include <thread>
#include <unistd.h>

#include "m1_bench.h"

namespace m1 {

class FakeBoard {
public:
    // boot_ms: silent at first, like an ESP32 that opening the port has just reset
    explicit FakeBoard(int boot_ms = 0) : board_(std::make_unique<m1_bench_t>()) {
        master_ = posix_openpt(O_RDWR | O_NOCTTY);
        if (master_ < 0 || grantpt(master_) != 0 || unlockpt(master_) != 0)
            throw std::runtime_error("no pseudo serial port");
        name_ = ptsname(master_);
        // keeps the port alive while no tool has it open, and raw from the start
        slave_ = open(name_.c_str(), O_RDWR | O_NOCTTY);
        termios t = {};
        tcgetattr(slave_, &t);
        cfmakeraw(&t);
        tcsetattr(slave_, TCSANOW, &t);
        fcntl(master_, F_SETFL, O_NONBLOCK);
        bench_init(board_.get(), 0x4D310002u, 0);
        thread_ = std::thread([this, boot_ms] { run(boot_ms); });
    }
    ~FakeBoard() {
        unplug();
        close(slave_);
        close(master_);
    }
    // The board falls silent.
    void unplug() {
        stop_ = true;
        if (thread_.joinable())
            thread_.join();
    }
    const std::string& port() const { return name_; }

private:
    void run(int boot_ms) {
        std::this_thread::sleep_for(std::chrono::milliseconds(boot_ms));
        auto next = std::chrono::steady_clock::now();
        uint8_t in[512];
        while (!stop_) {
            next += std::chrono::milliseconds(1);
            std::this_thread::sleep_until(next);
            const ssize_t n = read(master_, in, sizeof in);
            if (n > 0)
                bench_raw(board_.get(), in, static_cast<uint32_t>(n));
            m1_ctrl_t& c = board_->ctrl;
            if (c.sim_flags_new) {  // sim_ctrl, as the esp32_simblower firmware
                c.sim_flags_new = false;
                m1_ctrl_set_estop(&c, (c.sim_flags & CT_SIM_ESTOP) != 0, board_->now_us);
                board_->sim.no_signal = (c.sim_flags & CT_SIM_NO_SIGNAL) != 0;
            }
            bench_step_ms(board_.get());
            if (board_->tx_len && write(master_, board_->tx, board_->tx_len) < 0)
                continue;  // nobody reads: the bytes are lost, as on a real port
        }
    }

    std::unique_ptr<m1_bench_t> board_;
    int master_ = -1, slave_ = -1;
    std::string name_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

}  // namespace m1

#endif
