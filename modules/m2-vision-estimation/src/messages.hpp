// The messages M2 sends and takes (shared/contract/protocol.md, version 1.2.0):
//   height   binary frame to M3 over serial, JSON to M5 over UDP, one per camera frame
//   command  from M5 (set, recalibrate); M2 answers each with one ack
//   command  to M4 in hand mode (mode hold, set centre_mm)
#pragma once
#include <cstdint>
#include <optional>

#include "common.hpp"

namespace m2 {

struct HeightMsg {
    uint32_t frame_no = 0;
    uint64_t capture_us = 0;
    double raw_mm = NaN;
    bool raw_valid = false;
    double filt_mm = NaN, vel_mm_s = NaN;
    bool filt_valid = false, bridged = false;
    double fps = 0;
    std::string reason;  // why raw is invalid

    // Extra JSON fields, only in hand mode (receivers ignore fields they do not know).
    bool hand_mode = false, hand_valid = false;
    double hand_mm = NaN, hand_target_mm = NaN;
    std::string hand_reason;

    uint8_t flags() const;
    std::string frame(uint32_t session, uint32_t seq) const;  // the bytes for M3
    std::string json(uint32_t session, int64_t t_ms, uint32_t seq) const;
};

struct Command {
    int64_t session = 0, request_id = -1;
    std::string cmd, param;
    double value = 0;
    std::string problem;  // an ack reason of the contract, or empty
};

Command read_command(const std::string& datagram);

struct Ack {
    bool ok = false;
    std::optional<double> applied;
    std::string reason = "ok", detail;
};
std::string write_ack(const Command& command, const Ack& ack, uint32_t session, int64_t t_ms);

std::string write_set(uint32_t session, int64_t t_ms, uint32_t request_id, const std::string& param,
                      double value, const char* src = "m2");
std::string write_mode(uint32_t session, int64_t t_ms, uint32_t request_id,
                       const std::string& mode);

// Problems of a message against the contract's tables; empty when it is right.
std::string contract_problems(const std::string& datagram);

}  // namespace m2
