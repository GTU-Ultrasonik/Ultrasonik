#include "link.hpp"

#include <algorithm>
#include <cmath>
#include <random>
#include <stdexcept>
#include <thread>

namespace m1 {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

namespace {

double seconds_between(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double>(b - a).count();
}

// Waits for the next tick. After a long pause (the computer was busy) it starts counting again from now
// instead of sending the missed commands in one burst.
void wait_tick(Clock::time_point& next, int ms) {
    next += milliseconds(ms);
    const auto now = Clock::now();
    if (now - next > milliseconds(50))
        next = now;
    std::this_thread::sleep_until(next);
}

// Never 0 and never the number of an earlier start: M1 ignores old sequence numbers of a session it knows.
uint32_t random_session() {
    std::random_device random;
    const auto now = static_cast<uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
    const auto session = static_cast<uint32_t>(random() ^ now ^ (now >> 32));
    return session ? session : 1u;
}

}  // namespace

const char* state_name(int state) {
    static const char* const names[] = {"off", "armed", "run", "fault", "estop"};
    return state >= 0 && state < 5 ? names[state] : "?";
}

const char* fault_name(int fault) {
    switch (fault) {
    case M1F_NONE: return "none";
    case M1F_LINK_LOST: return "link lost";
    case M1F_NO_SPEED_AT_START: return "no speed at start";
    case M1F_SPEED_LOST: return "speed lost";
    case M1F_ESTOP: return "E-stop";
    case M1F_POWER_UP: return "power-up";
    case M1F_INTERNAL: return "self-check";
    case M1F_NEW_SESSION: return "new M3 session";
    default: return "?";
    }
}

int cycles(double seconds) { return static_cast<int>(std::lround(seconds * 100)); }

// --- links ---------------------------------------------------------------------------------------

std::vector<FanState> Link::decode(const uint8_t* data, size_t n, double t_s) {
    std::vector<FanState> out;
    ct_frame_t frame;
    ct_fan_state_t m;
    for (size_t i = 0; i < n; ++i) {
        if (!ct_decoder_feed(&decoder_, data[i], &frame) || frame.type != CT_FAN_STATE ||
            !ct_unpack_fan_state(frame.payload, frame.len, &m))
            continue;
        out.push_back({t_s, m.bottom_rpm, m.bottom_power_pm, m.top_power_pm, m.state, m.fault_code, m.echo_seq});
    }
    return out;
}

VirtualBoard::VirtualBoard(double gain, bool paced)
    : bench_(std::make_unique<m1_bench_t>()), paced_(paced), next_(Clock::now()) {
    bench_init(bench_.get(), 0x4D310001u, 0);
    bench_->sim.gain = static_cast<float>(gain);
}

std::vector<FanState> VirtualBoard::cycle(const Bytes& data, int ms) {
    if (paced_)
        wait_tick(next_, ms);
    bench_raw(bench_.get(), data.data(), static_cast<uint32_t>(data.size()));
    Bytes sent;
    for (int i = 0; i < ms; ++i) {
        bench_step_ms(bench_.get());
        sent.insert(sent.end(), bench_->tx, bench_->tx + bench_->tx_len);
    }
    return decode(sent.data(), sent.size(), (bench_->now_us / 1000u) / 1000.0);
}

bool VirtualBoard::set_sim(uint8_t flags) {
    m1_ctrl_set_estop(&bench_->ctrl, (flags & CT_SIM_ESTOP) != 0, bench_->now_us);
    bench_->sim.no_signal = (flags & CT_SIM_NO_SIGNAL) != 0;
    bench_->sim.stalled = (flags & CT_SIM_STALL) != 0;
    bench_->frozen = (flags & CT_SIM_FREEZE) != 0;
    return true;
}

SerialBoard::SerialBoard(const std::string& port, int baud, double wait_s) : port_(port, baud) {
    start_ = heard_ = Clock::now();
    while (receive().empty()) {
        if (seconds_between(start_, Clock::now()) > wait_s) {
            throw std::runtime_error("no fan_state from " + port +
                                     ": is the M1 firmware on the board, and is this the right port?");
        }
        std::this_thread::sleep_for(milliseconds(5));
    }
    next_ = Clock::now();
}

std::vector<FanState> SerialBoard::receive() {
    uint8_t buffer[4096];
    const size_t n = port_.read(buffer, sizeof buffer);
    const auto now = Clock::now();
    auto states = decode(buffer, n, seconds_between(start_, now));
    if (!states.empty())
        heard_ = now;
    return states;
}

std::vector<FanState> SerialBoard::cycle(const Bytes& data, int ms) {
    if (!data.empty())
        port_.write(data.data(), data.size());
    wait_tick(next_, ms);
    auto states = receive();
    if (seconds_between(heard_, Clock::now()) > 1.0)
        throw std::runtime_error("the board stopped answering (no fan_state for 1 s)");
    return states;
}

// --- stand-in M3 ---------------------------------------------------------------------------------

M3Player::M3Player(Link& link, OnSample callback)
    : on_sample(std::move(callback)), link_(link), session_(random_session()) {}

Bytes M3Player::frame(uint8_t type, const uint8_t* payload, uint8_t n) {
    Bytes out(CT_MAX_FRAME);
    out.resize(ct_encode_frame(out.data(), type, session_, ++seq_, payload, n));
    return out;
}

std::vector<FanState> M3Player::step(const Bytes& data, const Command& command) {
    Bytes all;
    all.swap(pending_);
    all.insert(all.end(), data.begin(), data.end());
    auto states = link_.cycle(all);
    for (const FanState& s : states) {
        last_ = s;
        have_state_ = true;
        if (on_sample)
            on_sample(command, s);
    }
    return states;
}

std::vector<FanState> M3Player::send(int rpm, int top, uint8_t flags) {
    const ct_fan_cmd_t m = {static_cast<uint16_t>(std::clamp(rpm, 0, 65535)), static_cast<uint8_t>(top), flags};
    uint8_t payload[CT_FAN_CMD_LEN];
    const uint8_t n = ct_pack_fan_cmd(payload, &m);
    return step(frame(CT_FAN_CMD, payload, n), {rpm, top, flags, false});
}

std::vector<FanState> M3Player::hold(int rpm, double seconds, int top) {
    std::vector<FanState> out;
    for (int i = cycles(seconds); i > 0; --i) {
        const auto states = send(rpm, top);
        out.insert(out.end(), states.begin(), states.end());
    }
    return out;
}

void M3Player::silent(double seconds) {
    for (int i = cycles(seconds); i > 0; --i)
        step({}, {});
}

bool M3Player::rearm(double timeout_s) {
    for (int i = cycles(timeout_s); i > 0; --i) {
        send(0, 0, CT_FCMD_REARM);
        if (have_state_ && last_.state == M1_ARMED)
            return true;
    }
    return false;
}

void M3Player::config(double kp, double ki, int rate_rpm_s, int power_limit_pm) {
    auto u16 = [](double v) { return static_cast<uint16_t>(std::clamp(v, 0.0, 65535.0)); };
    const ct_fan_config_t m = {u16(std::round(kp * 1000)), u16(std::round(ki * 1000)), u16(rate_rpm_s),
                               u16(power_limit_pm)};
    uint8_t payload[CT_FAN_CONFIG_LEN];
    const uint8_t n = ct_pack_fan_config(payload, &m);
    Command command;
    command.config = true;
    step(frame(CT_FAN_CONFIG, payload, n), command);
}

void M3Player::set_sim(uint8_t flags) {
    if (!link_.set_sim(flags)) {
        const Bytes sim = frame(CT_SIM_CTRL, &flags, CT_SIM_CTRL_LEN);
        pending_.insert(pending_.end(), sim.begin(), sim.end());
    }
}

}  // namespace m1
