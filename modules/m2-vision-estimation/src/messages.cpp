#include "messages.hpp"

#include <algorithm>
#include <cstring>

#include "uc_msg.h"
#include "ultrasonik_contract.h"

namespace m2 {

namespace {

int16_t to_i16(double v) {
    return static_cast<int16_t>(std::clamp(std::nearbyint(v), -32768.0, 32767.0));
}

class Writer {
public:
    Writer() {
        uj_w_init(&w_, buffer_, sizeof buffer_);
        uj_w_obj(&w_);
    }
    Writer& text(const char* key, const std::string& v) {
        uj_w_key(&w_, key);
        uj_w_str(&w_, v.c_str());
        return *this;
    }
    Writer& whole(const char* key, int64_t v) {
        uj_w_key(&w_, key);
        uj_w_int(&w_, v);
        return *this;
    }
    Writer& yes_no(const char* key, bool v) {
        uj_w_key(&w_, key);
        uj_w_bool(&w_, v);
        return *this;
    }
    // One decimal, or null when the value is not valid.
    Writer& tenth(const char* key, double v, bool valid = true) {
        uj_w_key(&w_, key);
        if (valid && std::isfinite(v))
            uj_w_num(&w_, std::nearbyint(v * 10) / 10);
        else
            uj_w_null(&w_);
        return *this;
    }
    Writer& number(const char* key, double v) {
        uj_w_key(&w_, key);
        uj_w_num(&w_, v);
        return *this;
    }
    std::string done() {
        uj_w_obj_end(&w_);
        if (uj_w_finish(&w_) < 0)
            throw Error("message longer than a datagram");
        return buffer_;
    }

private:
    char buffer_[UC_MAX_DATAGRAM];
    uj_w w_;
};

Writer header(const char* type, const char* src, uint32_t session, int64_t t_ms) {
    Writer w;
    w.text("type", type).text("src", src).whole("session", session).whole("t", t_ms);
    return w;
}

}  // namespace

uint8_t HeightMsg::flags() const {
    return static_cast<uint8_t>((raw_valid ? UC_HFLAG_RAW_VALID : 0) |
                                (filt_valid ? UC_HFLAG_FILT_VALID : 0) |
                                (bridged ? UC_HFLAG_BRIDGED : 0));
}

std::string HeightMsg::frame(uint32_t session, uint32_t seq) const {
    uc_height_t m{};
    m.raw_mm = to_i16(raw_valid ? raw_mm : 0);
    m.filt_mm = to_i16(filt_valid ? filt_mm : 0);
    m.vel_mm_s = to_i16(filt_valid ? vel_mm_s : 0);
    m.flags = flags();
    m.frame_no = frame_no;
    m.capture_us = capture_us;
    m.fps_x10 = static_cast<uint16_t>(std::clamp(std::nearbyint(fps * 10), 0.0, 65535.0));
    uint8_t payload[UC_HEIGHT_LEN], out[UC_MAX_FRAME];
    const uint8_t n = uc_pack_height(payload, &m);
    const size_t size = uc_encode_frame(out, UC_HEIGHT, session, seq, payload, n);
    return std::string(reinterpret_cast<const char*>(out), size);
}

std::string HeightMsg::json(uint32_t session, int64_t t_ms, uint32_t seq) const {
    Writer w = header("height", "m2", session, t_ms);
    w.whole("seq", seq)
        .whole("frame", frame_no)
        .whole("capture_us", static_cast<int64_t>(capture_us));
    w.tenth("raw_mm", raw_mm, raw_valid).yes_no("raw_valid", raw_valid);
    w.tenth("filt_mm", filt_mm, filt_valid).tenth("vel_mm_s", vel_mm_s, filt_valid);
    w.yes_no("filt_valid", filt_valid).yes_no("bridged", bridged).tenth("fps", fps);
    if (!reason.empty())
        w.text("reason", reason);
    if (hand_mode) {
        w.tenth("hand_mm", hand_mm, hand_valid).yes_no("hand_valid", hand_valid);
        w.tenth("hand_target_mm", hand_target_mm);
        if (!hand_reason.empty())
            w.text("hand_reason", hand_reason);
    }
    return w.done();
}

Command read_command(const std::string& datagram) {
    Command c;
    Json m;
    try {
        m = Json::parse(datagram);
    } catch (const Error&) {
        c.problem = "unknown_command";
        return c;
    }
    c.session = static_cast<int64_t>(m.num_or("session", 0));
    if (const Json* id = m.find("request_id"); id && id->kind == Json::NUMBER)
        c.request_id = static_cast<int64_t>(id->number);
    c.cmd = m.str_or("cmd", "");
    if (m.str_or("type", "") != "command" || c.request_id < 0) {
        c.problem = "unknown_command";
        return c;
    }
    if (c.cmd == "recalibrate")
        return c;
    if (c.cmd != "set") {
        c.problem = "unknown_command";
        return c;
    }
    c.param = m.str_or("param", "");
    const Json* value = m.find("value");
    const bool is_number = value && value->kind == Json::NUMBER;
    c.value = is_number ? value->number : 0;
    if (c.param == "hand_follow") {  // M2's own switch, not a contract parameter yet
        c.problem = !is_number                     ? "not_a_number"
                    : c.value != 0 && c.value != 1 ? "out_of_range"
                                                   : "";
        return c;
    }
    const uc_param* known = uc_param_by_name(c.param.c_str());
    if (c.param != "threshold" && c.param != "filter_strength")
        c.problem = "unknown_param";
    else if (!is_number)
        c.problem = "not_a_number";
    else if (!known || c.value < known->min || c.value > known->max)
        c.problem = "out_of_range";
    return c;
}

std::string write_ack(const Command& command, const Ack& ack, uint32_t session, int64_t t_ms) {
    Writer w = header("ack", "m2", session, t_ms);
    w.whole("request_id", std::max<int64_t>(command.request_id, 0));
    w.text("cmd", command.cmd).yes_no("ok", ack.ok);
    if (!command.param.empty())
        w.text("param", command.param);
    if (ack.applied)
        w.number("applied", *ack.applied);
    w.text("reason", ack.reason);
    if (!ack.detail.empty())
        w.text("detail", ack.detail);
    return w.done();
}

std::string write_set(uint32_t session, int64_t t_ms, uint32_t request_id, const std::string& param,
                      double value, const char* src) {
    Writer w = header("command", src, session, t_ms);
    return w.whole("request_id", request_id)
        .text("cmd", "set")
        .text("param", param)
        .number("value", value)
        .done();
}

std::string write_mode(uint32_t session, int64_t t_ms, uint32_t request_id,
                       const std::string& mode) {
    Writer w = header("command", "m2", session, t_ms);
    return w.whole("request_id", request_id).text("cmd", "mode").text("mode", mode).done();
}

std::string contract_problems(const std::string& datagram) {
    uj_tok tokens[UC_MAX_TOKENS];
    uj_doc doc;
    char reason[UC_PROBLEM_LEN] = "";
    if (!uc_decode(&doc, datagram.data(), datagram.size(), tokens, UC_MAX_TOKENS, reason,
                   sizeof reason))
        return reason;
    uc_problem problems[4];
    const int n = std::min(uc_validate(&doc, 0, problems, 4), 4);
    std::string out;
    for (int i = 0; i < n; ++i)
        out += std::string(i ? "; " : "") + problems[i].text;
    return out;
}

}  // namespace m2
