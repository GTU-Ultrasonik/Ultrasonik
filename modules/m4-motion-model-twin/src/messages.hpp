// JSON messages M4 sends and receives, as written in shared/contract/protocol.md (version 1.2.0).
// One message is one UDP datagram. The contract's field and parameter names appear in messages.cpp
// only; the rest of M4 uses its own setting names (centre_mm is "centre", freq_hz is "frequency").
#pragma once
#include <cstring>
#include <memory>
#include <optional>
#include <sstream>

#include "trajectory.hpp"
#include "uc_json.h"

namespace m4 {

constexpr size_t MAX_DATAGRAM = 1400;

std::optional<Value> parse_number(const std::string& text);  // "3" -> whole, "3.0" -> decimal

// --- Reading JSON --------------------------------------------------------------------------------

// One value inside a JSON text. A missing field is a node too; asking it for content throws Error.
class JsonNode {
public:
    JsonNode(const uj_doc* doc, int index, const char* name)
        : doc_(doc), index_(index), name_(name) {}
    JsonNode operator[](const char* key) const;
    std::vector<JsonNode> items() const;
    bool is_null() const;  // missing or null
    double number() const;
    long long whole() const;
    bool yes() const;
    std::string text() const;
    std::string text_or(const char* other) const { return is_null() ? other : text(); }
    Value value() const;

private:
    int type() const { return index_ < 0 ? -1 : doc_->tok[index_].type; }
    [[noreturn]] void wrong(const char* what) const;
    const uj_doc* doc_;
    int index_;
    const char* name_;
};

class Json {
public:
    explicit Json(std::string text);  // throws Error
    Json(const Json&) = delete;
    JsonNode root() const { return {&doc_, 0, "message"}; }
    operator JsonNode() const { return root(); }

private:
    std::string text_;
    std::unique_ptr<uj_tok[]> tokens_;
    uj_doc doc_{};
};

// --- Messages ------------------------------------------------------------------------------------

struct Header {
    std::string type, src;
    long long session = 0, t_ms = 0;
};

struct Command {
    Header header;
    long long request_id = 0;
    std::string cmd;        // "set" or "mode"; the others are not for M4
    std::string parameter;  // M4's name of the setting, e.g. "frequency"
    Value value;            // in M4's units
    std::string problem;  // "" or the contract's reason why it cannot be used, e.g. "out_of_range"
    std::string detail;   // the same as a sentence
};

struct Ack {
    Header header;
    long long request_id = 0;
    std::string cmd, parameter;  // M4's name of the setting
    Value applied;               // the value in force, in M4's units
    bool accepted = false;
    std::string reason;  // "ok" or one of the contract's reasons, e.g. "infeasible"
    std::string detail;  // the whole sentence; M4 adds it, other modules do not
    const std::string& why() const { return detail.empty() ? reason : detail; }
};

struct Status {
    Header header;
    std::string state = "run";  // idle, launch, run or fault
    std::string mode = "hold";  // hold, wave or game
    std::string fault = "none";
    std::optional<double> target, height;
    double bottom_rpm = 0, bottom_power = 0, top_power = 0;
    std::optional<double> wanted_rpm;  // what M3 asks M1 for; only written, M4 does not use it
    // Zone game, only in game mode:
    std::optional<std::string> game_phase;  // waiting, countdown, playing, paused or over
    std::optional<long long> game_score, game_zone;
    std::optional<bool> game_in_zone;
};

// The hand that M2 sees in hand mode, as it writes it into `height`. These fields are not in the
// contract, which lets a sender add some; without them, or when they cannot be read, `on` is false.
struct HandReading {
    bool on = false;               // hand mode is on
    std::optional<double> height;  // of the fingers' middle (mm); nothing without a hand
    std::string note;              // why there is none, e.g. "no hand"
};

Header read_header(const JsonNode& message);
Command read_command(const JsonNode& message);
Ack read_ack(const JsonNode& message);
Status read_status(const JsonNode& message);
std::vector<TargetPoint> read_target_points(const JsonNode& message);
std::optional<double> read_model_height(
    const JsonNode& message);                                // nothing when there is no ghost ball
std::optional<double> read_height(const JsonNode& message);  // nothing when no height was valid
HandReading read_hand(const JsonNode& height_message);       // never throws

std::string write_target_points(long long session, long long t_ms,
                                const std::vector<TargetPoint>& points);
std::string write_ack(long long session, long long t_ms, const Command& command,
                      const Decision& decision);
std::string write_model_height(long long session, long long t_ms, double height, bool restarted);
// The control board's messages, for its stand-ins and for `m4 board`. `reason` is "ok" or one of
// the contract's reasons for a refusal.
std::string write_status(const Status& status);
std::string write_board_ack(long long session, long long t_ms, const Command& command,
                            const std::string& reason);
// Sent by the stand-ins of the other modules only:
std::string write_command(long long session, long long t_ms, long long request_id,
                          const std::string& setting, const Value& value);
std::string write_height(long long session, long long t_ms, double height, double velocity,
                         int frame, double fps, const HandReading& hand = {});

}  // namespace m4
