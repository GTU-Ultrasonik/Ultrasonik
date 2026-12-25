// The commands of the `m2` program that are not the program itself. Each returns the exit code.
#pragma once
#include <atomic>
#include <csignal>

#include "pipeline.hpp"

namespace m2 {

extern volatile std::sig_atomic_t interrupted;  // set by Ctrl+C

int bench_fps(const Config& config, double seconds);   // T2.1
int bench_ball(const Config& config, double seconds);  // is the ball seen? needs no marks
int bench_rod(const Config& config);                   // T2.3
int bench_hand(const Config& config, double seconds);
int bench_delay(const Config& config, const std::string& port,
                int repetitions);  // T2.1, second half

// Stand-ins for the partners.
int receive_udp(int port, double seconds);                              // plays M5 or M4
int receive_serial(const std::string& port, int baud, double seconds);  // plays M3
int send_command(const std::string& param, double value, int port);     // plays M5

}  // namespace m2
