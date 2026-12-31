#include "messages.hpp"

#include "uc_msg.h"
#include "uc_tables.h"

#include <charconv>

namespace m4 {

std::optional<Value> parse_number(const std::string& text) {
    if (text.empty() || text.find_first_not_of("0123456789+-.eE") != std::string::npos)
        return {};
    char* end = nullptr;
    if (text.find_first_of(".eE") == std::string::npos) {
        long long whole = std::strtoll(text.c_str(), &end, 10);
        if (!*end)
            return Value(whole);
    } else {
        double decimal = std::strtod(text.c_str(), &end);
        if (!*end && std::isfinite(decimal))
            return Value(decimal);
    }
    return {};
}

std::string show(const Value& value) {
    if (auto text = std::get_if<std::string>(&value))
        return "'" + *text + "'";
    if (auto yes = std::get_if<bool>(&value))
        return *yes ? "True" : "False";
    if (auto whole = std::get_if<long long>(&value))
        return std::to_string(*whole);
    if (auto decimal = std::get_if<double>(&value)) {
        char buffer[32];
        return std::string(buffer, uj_fmt_double(buffer, *decimal));
    }
    return "None";
}

// --- Reading JSON --------------------------------------------------------------------------------

Json::Json(std::string text) : text_(std::move(text)) {
    const size_t most = text_.size() / 2 + 2;  // tokens a text of this length can hold
    tokens_.reset(new uj_tok[most]);           // not filled with zeros: the parser writes them
    uj_err error =
        uj_parse(&doc_, text_.data(), text_.size(), tokens_.get(), static_cast<uint32_t>(most));
    if (error != UJ_OK)
        throw Error(std::string("not valid JSON: ") + uj_err_name(error));
    if (tokens_[0].type != UJ_OBJ)
        throw Error("a message must be a JSON object");
}

void JsonNode::wrong(const char* what) const {
    throw Error(std::string("field '") + name_ + "' must be " + what);
}
JsonNode JsonNode::operator[](const char* key) const {
    if (type() != UJ_OBJ)
        wrong("an object");
    return {doc_, uj_get(doc_, index_, key), key};
}
std::vector<JsonNode> JsonNode::items() const {
    if (type() != UJ_ARR)
        wrong("a list");
    std::vector<JsonNode> out;
    for (int i = index_ + 1; out.size() < doc_->tok[index_].size;
         i = static_cast<int>(doc_->tok[i].next)) {
        out.push_back({doc_, i, name_});
    }
    return out;
}
bool JsonNode::is_null() const {
    return index_ < 0 || type() == UJ_NULL;
}
double JsonNode::number() const {
    if (type() != UJ_NUM)
        wrong("a number");
    return uj_num(doc_, index_);
}
long long JsonNode::whole() const {
    if (type() != UJ_NUM || !doc_->tok[index_].is_int)
        wrong("a whole number");
    return uj_i64(doc_, index_);
}
bool JsonNode::yes() const {
    if (type() != UJ_TRUE && type() != UJ_FALSE)
        wrong("true or false");
    return type() == UJ_TRUE;
}
std::string JsonNode::text() const {
    if (type() != UJ_STR)
        wrong("a text");
    std::string out(doc_->tok[index_].len + 1, '\0');
    out.resize(static_cast<size_t>(std::max(0, uj_str(doc_, index_, out.data(), out.size()))));
    return out;
}
Value JsonNode::value() const {
    switch (type()) {
        case UJ_TRUE:
            return true;
        case UJ_FALSE:
            return false;
        case UJ_STR:
            return text();
        case UJ_NUM:
            return doc_->tok[index_].is_int ? Value(whole()) : Value(number());
        default:
            return {};
    }
}

// --- Writing JSON --------------------------------------------------------------------------------

namespace {

// The shortest text that reads back as the same number. uj_w_num writes the same number but finds
// it by trying printf again and again; that took most of the time of a message.
void write_number(uj_w* w, double x) {
    char text[32];
    const char* end = std::to_chars(text, text + sizeof text, x).ptr;
    uj_w_raw(w, text, static_cast<size_t>(end - text));
}

// Builds one message: Message("ack", ...).add("req", 7).done()
class Message {
public:
    Message(const char* type, const char* src, long long session, long long t_ms) {
        uj_w_init(&w_, buffer_, sizeof buffer_);
        uj_w_obj(&w_);
        add("type", std::string(type))
            .add("src", std::string(src))
            .add("session", session)
            .add("t", t_ms);
    }
    Message& add(const char* key, const Value& value) {
        uj_w_key(&w_, key);
        if (auto text = std::get_if<std::string>(&value))
            uj_w_str(&w_, text->c_str());
        else if (auto yes = std::get_if<bool>(&value))
            uj_w_bool(&w_, *yes);
        else if (auto whole = std::get_if<long long>(&value))
            uj_w_int(&w_, *whole);
        else if (auto decimal = std::get_if<double>(&value))
            write_number(&w_, *decimal);
        else
            uj_w_null(&w_);
        return *this;
    }
    std::string done() {
        uj_w_obj_end(&w_);
        int length = uj_w_finish(&w_);
        if (length < 0)
            throw Error("message too long");
        return std::string(buffer_, static_cast<size_t>(length));
    }
    uj_w* raw() { return &w_; }

private:
    char buffer_[MAX_DATAGRAM];
    uj_w w_;
};

// The header of a message that must be of this type.
Header header_of(const JsonNode& message, const char* type) {
    Header header = read_header(message);
    if (header.type != type)
        throw Error(std::string("expected type '") + type + "', got '" + header.type + "'");
    return header;
}

double one_decimal(double x) {
    return std::nearbyint(x * 10) / 10;
}

Value number_or_null(const std::optional<double>& x) {
    return x ? Value(one_decimal(*x)) : Value();
}

// The contract's names of M4's settings. `scale` turns the contract's unit into M4's.
struct Name {
    const char* contract;
    const char* setting;
    double scale;
};
constexpr Name SETTINGS[] = {{"centre_mm", "centre", 1},
                             {"amp_up_mm", "upper_amplitude", 1},
                             {"amp_down_mm", "lower_amplitude", 1},
                             {"freq_hz", "frequency", 1},
                             {"rise_fall_ratio", "rise_fall_ratio", 1},
                             {"top_assist", "top_assist", 1000},
                             {"ff_enable", "feed_forward", 1}};

const Name* by_setting(const std::string& name) {
    for (const Name& n : SETTINGS)
        if (name == n.setting)
            return &n;
    return nullptr;
}
const Name* by_contract(const std::string& name) {
    for (const Name& n : SETTINGS)
        if (name == n.contract)
            return &n;
    return nullptr;
}
Value scaled(const Value& value, double factor) {
    double x;
    return factor != 1 && to_number(value, x) ? Value(x * factor) : value;
}

}  // namespace

std::string write_target_points(long long session, long long t_ms,
                                const std::vector<TargetPoint>& points) {
    Message message("target_points", "m4", session, t_ms);
    uj_w* w = message.raw();
    uj_w_key(w, "points");
    uj_w_arr(w);
    for (const TargetPoint& p : points) {
        uj_w_obj(w);
        uj_w_key(w, "t");
        uj_w_int(w, p.t_ms);
        uj_w_key(w, "h");
        write_number(w, std::nearbyint(p.height * 100) / 100);  // 0.01 mm
        uj_w_key(w, "ff");
        uj_w_int(w, p.feed_forward);
        uj_w_key(w, "top");
        uj_w_int(w, p.assist);
        uj_w_obj_end(w);
    }
    uj_w_arr_end(w);
    return message.done();
}

std::string write_ack(long long session, long long t_ms, const Command& command,
                      const Decision& d) {
    Message message("ack", "m4", session, t_ms);
    message.add("request_id", command.request_id)
        .add("cmd", command.cmd)
        .add("ok", d.accepted)
        .add("pending", false);
    if (command.cmd == "set") {  // the value in force now, in the contract's unit
        const Name* name = by_setting(command.parameter);
        message.add("param", std::string(name ? name->contract : command.parameter.c_str()));
        message.add("applied", scaled(d.applied, name ? 1 / name->scale : 1));
    }
    if (d.accepted) {
        message.add("reason", std::string("ok"));
    } else {
        message.add("reason",
                    command.problem.empty() ? std::string("infeasible") : command.problem);
        message.add("detail", d.reason);
    }
    return message.done();
}

std::string write_model_height(long long session, long long t_ms, double height, bool restarted) {
    return Message("model_height", "m4", session, t_ms)
        .add("h_mm", one_decimal(height))
        .add("valid", true)
        .add("reset", restarted)
        .done();
}

std::string write_command(long long session, long long t_ms, long long request_id,
                          const std::string& setting, const Value& value) {
    Message message("command", "m5", session, t_ms);
    message.add("request_id", request_id);
    if (setting == "mode") {
        return message.add("cmd", std::string("mode"))
            .add("mode",
                 value == Value(std::string("asymmetric")) ? Value(std::string("asym")) : value)
            .done();
    }
    const Name* name = by_setting(setting);
    return message.add("cmd", std::string("set"))
        .add("param", std::string(name ? name->contract : setting.c_str()))
        .add("value", scaled(value, name ? 1 / name->scale : 1))
        .done();
}

std::string write_status(const Status& s) {
    Message message("status", "m3", s.header.session, s.header.t_ms);
    message.add("state", s.state)
        .add("fault", s.fault)
        .add("mode", s.mode)
        .add("target_valid", s.target.has_value())
        .add("target_mm", number_or_null(s.target))
        .add("h_used_mm", number_or_null(s.height))
        .add("rpm", rounded(s.bottom_rpm))
        .add("bottom_power_pm", rounded(s.bottom_power))
        .add("top_power_pm", rounded(s.top_power));
    if (s.wanted_rpm)
        message.add("n_wanted_rpm", rounded(*s.wanted_rpm));
    if (s.mode == "game" && s.game_phase) {
        for (int i = 0; i < 5; ++i)
            if (s.game_phase == uc_enum_name(UC_ENUM_GAME_PHASE, i))
                message.add("game_phase", static_cast<long long>(i));
        message.add("game_score", s.game_score.value_or(0))
            .add("game_zone", s.game_zone.value_or(0))
            .add("game_in_zone", s.game_in_zone.value_or(false));
    }
    return message.done();
}

std::string write_board_ack(long long session, long long t_ms, const Command& command,
                            const std::string& reason) {
    return Message("ack", "m3", session, t_ms)
        .add("request_id", command.request_id)
        .add("cmd", command.cmd)
        .add("ok", reason == "ok")
        .add("pending", false)
        .add("reason", reason)
        .done();
}

std::string write_height(long long session, long long t_ms, double height, double velocity,
                         int frame, double fps, const HandReading& hand) {
    Message message("height", "m2", session, t_ms);
    message.add("raw_mm", one_decimal(height))
        .add("raw_valid", true)
        .add("filt_mm", one_decimal(height))
        .add("vel_mm_s", rounded(velocity))
        .add("filt_valid", true)
        .add("bridged", false)
        .add("frame", static_cast<long long>(frame))
        .add("capture_us", t_ms * 1000)
        .add("fps", fps);
    if (hand.on) {
        message.add("hand_mm", number_or_null(hand.height))
            .add("hand_valid", hand.height.has_value());
        if (!hand.note.empty())
            message.add("hand_reason", hand.note);
    }
    return message.done();
}

// --- Reading messages ----------------------------------------------------------------------------

Header read_header(const JsonNode& m) {
    Header header{m["type"].text(), m["src"].text(), m["session"].whole(), m["t"].whole()};
    if (header.type.empty() || header.src.empty())
        throw Error("fields 'type' and 'src' must not be empty");
    return header;
}

Command read_command(const JsonNode& m) {
    Command c;
    c.header = header_of(m, "command");
    c.request_id = m["request_id"].whole();
    c.cmd = m["cmd"].text();
    if (c.cmd == "mode") {
        c.parameter = "mode";
        const std::string mode = m["mode"].text();
        c.value = mode == "asym" ? std::string("asymmetric") : mode;
    } else if (c.cmd == "set") {
        const std::string name = m["param"].text();
        const Name* known = by_contract(name);
        double number = 0;
        c.value = m["value"].value();
        const bool is_number = to_number(c.value, number);
        c.problem = known ? uc_check_parameter(name.c_str(), is_number, number) : "unknown_param";
        if (c.problem == "ok") {
            c.problem.clear();
        } else if (c.problem == "unknown_param") {
            c.detail = "unknown parameter '" + name + "'";
        } else if (c.problem == "not_a_number") {
            c.detail = name + " must be a number";
        } else {
            c.detail =
                format("%s %g is outside the range %g to %g", name.c_str(), number,
                       uc_param_by_name(name.c_str())->min, uc_param_by_name(name.c_str())->max);
        }
        c.parameter = known ? known->setting : name;
        c.value = scaled(c.value, known ? known->scale : 1);
    } else {
        c.problem = "unknown_command";
        c.detail = "M4 does not take the command '" + c.cmd + "'";
    }
    return c;
}

Ack read_ack(const JsonNode& m) {
    Ack ack;
    ack.header = header_of(m, "ack");
    ack.request_id = m["request_id"].whole();
    ack.cmd = m["cmd"].text();
    ack.parameter = m["param"].text_or("");
    ack.applied = m["applied"].value();
    ack.accepted = m["ok"].yes();
    ack.reason = m["reason"].text();
    ack.detail = m["detail"].text_or("");
    if (const Name* name = by_contract(ack.parameter)) {
        ack.parameter = name->setting;
        ack.applied = scaled(ack.applied, name->scale);
    }
    return ack;
}

Status read_status(const JsonNode& m) {
    Status s;
    s.header = header_of(m, "status");
    s.state = m["state"].text();
    s.mode = m["mode"].text();
    s.fault = m["fault"].text();
    if (m["target_valid"].value() != Value(false) && !m["target_mm"].is_null())
        s.target = m["target_mm"].number();
    if (!m["h_used_mm"].is_null())
        s.height = m["h_used_mm"].number();
    s.bottom_rpm = m["rpm"].number();
    s.bottom_power = m["bottom_power_pm"].number();
    s.top_power = m["top_power_pm"].number();
    if (s.mode != "game")
        return s;
    if (!m["game_phase"].is_null()) {
        const int number = static_cast<int>(m["game_phase"].whole());
        const char* phase = uc_enum_name(UC_ENUM_GAME_PHASE, number);
        if (!phase)
            throw Error("field 'game_phase' is not one of the contract's phases");
        s.game_phase = phase;
    }
    if (!m["game_score"].is_null())
        s.game_score = m["game_score"].whole();
    if (!m["game_zone"].is_null())
        s.game_zone = m["game_zone"].whole();
    if (!m["game_in_zone"].is_null())
        s.game_in_zone = m["game_in_zone"].yes();
    return s;
}

std::optional<double> read_height(const JsonNode& m) {
    header_of(m, "height");
    if (!m["filt_valid"].yes())
        return {};
    return m["filt_mm"].number();
}

HandReading read_hand(const JsonNode& m) {
    try {
        HandReading hand;
        hand.on = !m["hand_valid"].is_null();
        if (hand.on && m["hand_valid"].yes())
            hand.height = m["hand_mm"].number();
        else if (hand.on)
            hand.note = m["hand_reason"].text_or("no hand");
        return hand;
    } catch (const Error&) {
        return {};  // the ball's height in the same message is still good
    }
}

std::vector<TargetPoint> read_target_points(const JsonNode& message) {
    header_of(message, "target_points");
    std::vector<TargetPoint> points;
    for (const JsonNode& p : message["points"].items()) {
        points.push_back({p["t"].whole(), p["h"].number(), static_cast<int>(p["ff"].whole()),
                          static_cast<int>(p["top"].whole())});
    }
    if (points.empty())
        throw Error("field 'points' must not be empty");
    return points;
}

std::optional<double> read_model_height(const JsonNode& m) {
    header_of(m, "model_height");
    if (!m["valid"].yes())
        return {};
    return m["h_mm"].number();
}

}  // namespace m4
