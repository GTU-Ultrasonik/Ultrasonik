#include "rig.hpp"

#include "uc_msg.h"
#include "uc_tables.h"

namespace m4 {

// --- Parts of the rig ----------------------------------------------------------------------------

Sheet load_sheet(const fs::path& path) {
    const Json file(read_file(path));
    Sheet sheet;
    for (const JsonNode& entry : file.root()["entries"].items()) {
        const std::string name = entry["id"].text();
        const double value = entry["value"].number();
        if (value <= 0)
            throw Error("dimension sheet: " + name + " must be positive");
        if (!sheet.emplace(name, value).second)
            throw Error("dimension sheet: " + name + " is written twice");
    }
    build_rig(sheet);  // throws when a size is missing
    if (sheet["ball.diameter"] >= sheet["tube.inner_diameter"])
        throw Error("dimension sheet: the ball must be smaller than the tube");
    return sheet;
}

std::vector<Part> build_rig(const Sheet& sheet) {
    auto d = [&](const char* name) {
        auto found = sheet.find(name);
        if (found == sheet.end())
            throw Error(std::string("dimension sheet: ") + name + " is missing");
        return static_cast<float>(found->second);
    };
    std::vector<Part> parts;
    auto add = [&](const char* name, Shape shape, Vec centre, Vec size, unsigned colour) {
        parts.push_back({name, shape, centre, size, colour});
    };

    // From the tube downwards: grille, flow straightener, plenum, bottom blower, base.
    const float tube = d("tube.length");
    const float outer = d("tube.outer_diameter");
    const float inner = d("tube.inner_diameter");
    float top = 0;  // upper side of the next part
    auto below = [&](const char* name, Shape shape, Vec size, unsigned colour) {
        add(name, shape, {0, top - size.y / 2, 0}, size, colour);
        top -= size.y;
    };
    below("bottom-grille", Shape::CYLINDER, {outer, d("bottom_grille.thickness"), outer}, LACQUER);
    below("straightener", Shape::CYLINDER, {outer, d("straightener.length"), outer}, LACQUER);
    below("plenum", Shape::BOX, {d("plenum.width"), d("plenum.height"), d("plenum.depth")},
          LACQUER);
    const float blower = d("bottom_blower.diameter");
    below("bottom-blower", Shape::WHEEL, {blower, d("bottom_blower.width"), blower}, LACQUER);
    const float base_top = top;
    below("base", Shape::BOX, {d("base.width"), d("base.thickness"), d("base.depth")}, LACQUER);
    parts.back().centre.x = d("base.width") / 2 - d("plenum.width");

    // Above the tube: the grille.
    const float grille = d("top_grille.thickness");
    add("top-grille", Shape::CYLINDER, {0, tube + grille / 2, 0}, {outer, grille, outer}, LACQUER);

    // What holds the tube: a ring at each end and two rods, behind the board's edge.
    const float ring = d("frame.collar_diameter"), ring_height = d("frame.collar_height");
    const float rod = d("frame.rod_diameter"), side = d("frame.rod_distance");
    const float rod_top = tube + grille;
    const float behind = -d("column.depth") / 2 - rod / 2 - 1;
    const float low_ring = -d("bottom_grille.thickness") - ring_height / 2;
    const float high_ring = rod_top - ring_height / 2;
    for (float y : {low_ring, high_ring}) {
        add("collar", Shape::CYLINDER, {0, y, 0}, {ring, ring_height, ring}, LACQUER);
        for (float x : {-side, side}) {
            const float width = side - ring / 2 + rod;
            add("clamp", Shape::BOX, {x * (1 - (width - rod) / 2 / side), y, behind},
                {width + 6, ring_height * 0.35f, rod + 5}, LACQUER);
        }
    }
    for (float x : {-side, side}) {
        add("rod", Shape::CYLINDER, {x, (base_top + rod_top) / 2, behind},
            {rod, rod_top - base_top, rod}, LACQUER);
    }

    // The board beside the tube with the LED strips of the zone game.
    const float board_left = d("column.distance_beside_axis"), board_front = d("column.depth") / 2;
    add("board", Shape::BOX,
        {board_left + d("column.width") / 2, base_top + d("column.height") / 2, 0},
        {d("column.width"), d("column.height"), d("column.depth")}, 0x84603f);
    const int strips = static_cast<int>(d("led.strips"));
    const int leds = static_cast<int>(d("led.strip_leds"));
    const float lowest = d("led.lowest_strip_height"), highest = d("led.highest_strip_height");
    const float size = d("led.size"), pitch = d("led.pitch"), first = d("led.first_distance");
    for (int strip = 0; strip < strips; ++strip) {
        const float y = lowest + (highest - lowest) * strip / (strips - 1);
        const float length = (leds - 1) * pitch;
        add("strip", Shape::BOX, {first + length / 2, y, board_front + 1},
            {length + size + 4, size + 4, 2}, 0x0c0e11);
        for (int led = 0; led < leds; ++led)
            add("led", Shape::BOX, {first + led * pitch, y, board_front + 3}, {size, size, 2}, 0);
    }

    // What moves: both balls and the target ring. They are drawn at the heights of the messages.
    const float ball = d("ball.diameter");
    add("target", Shape::RING, {}, {outer + 14, 4.4f, outer + 14}, 0xff8a1e);
    add("ball", Shape::SPHERE, {}, {ball, ball, ball}, 0xe9e8e3);
    add("ghost", Shape::SPHERE, {}, {ball, ball, ball}, 0x7fc4ff);

    // The glass comes last, because one sees through it.
    for (int mark = 1; mark <= static_cast<int>(d("marks.count")); ++mark) {
        add("mark", Shape::RING, {0, mark * d("marks.spacing"), 0},
            {outer + 1, d("marks.band_height"), outer + 1}, 0x9a9b9c);
    }
    add("tube-inner", Shape::CYLINDER, {0, tube / 2, 0}, {inner, tube, inner}, 0xd6efff);
    add("tube-outer", Shape::CYLINDER, {0, tube / 2, 0}, {outer, tube, outer}, 0xd6efff);
    return parts;
}

// --- Messages over time --------------------------------------------------------------------------

namespace {

constexpr double NO_DATA_AFTER_MS = 3000, GHOST_HIDE_AFTER_MS = 500, RESTART_BACKSTEP_MS = 1000;
constexpr double HAND_MODE_AFTER_MS = 500, HAND_FADES_MS = 240;
constexpr int HAND_LOOKS = 12;
// Commands for the same setting this close together are one movement: the hand tracking sends up to
// ten heights a second and repeats the last one every 2 s, the phone app sends up to sixty.
constexpr double STREAM_MS = 500, REPEATED_MS = 2500;

std::string plain(const Value& value) {  // 200 instead of 200.0, sine instead of 'sine'
    if (auto text = std::get_if<std::string>(&value))
        return *text;
    double number;
    return to_number(value, number) ? format("%g", number) : show(value);
}

// "frequency = 0.2", or only "start" for a command without a value
std::string line_of(const std::string& cmd, const std::string& parameter, const Value& value) {
    const std::string& name = parameter.empty() ? cmd : parameter;
    return value == Value() ? name : name + " = " + plain(value);
}

}  // namespace

bool RigData::add(double rx, const JsonNode& message) {
    try {
        const std::string type = message["type"].text();
        // The gateway's clock started again.
        if (last >= first && rx < last - RESTART_BACKSTEP_MS) {
            const int count = restarts + 1;
            *this = RigData();
            restarts = count;
        }
        if (type == "height") {
            const HandReading hand = read_hand(message);
            if (hand.on || !hand_mode_.empty())
                hand_mode_.add(rx, hand);
            if (hand.height)
                hands_.add(rx, *hand.height);
            if (auto height = read_height(message))
                heights_.add(rx, *height);
        } else if (type == "status") {
            statuses_.add(rx, read_status(message));
        } else if (type == "model_height") {
            if (auto height = read_model_height(message))
                ghosts_.add(rx, *height);
        } else if (type == "command") {
            const Command c = read_command(message);
            commands_.push_back({c.request_id, rx, -1, line_of(c.cmd, c.parameter, c.value),
                                 c.parameter, false, ""});
        } else if (type == "ack") {
            const Ack ack = read_ack(message);
            const std::string setting = ack.cmd == "mode" ? "mode" : ack.parameter;
            const std::string text =
                line_of(ack.cmd, ack.parameter, ack.accepted ? ack.applied : Value());
            // Numbers alone do not tell commands apart: M2 counts its own from 1, as M5 does. The
            // contract lets an answer leave out the setting; then the number has to do.
            const bool unnamed = ack.cmd == "set" && setting.empty();
            auto c = std::find_if(commands_.rbegin(), commands_.rend(), [&](const SentCommand& s) {
                return s.id == ack.request_id && (unnamed || s.setting == setting);
            });
            const bool known = c != commands_.rend();
            const bool same = known && c->accepted == ack.accepted && c->reason == ack.why() &&
                              (c->text == text || !ack.accepted || ack.cmd != "set");
            if (known && c->answered_at < 0) {
                c->answered_at = rx;
                c->accepted = ack.accepted;
                c->reason = ack.why();
            } else if (!same) {
                // An answer without its command: browsers see only answers, and nobody but M4 sees
                // the commands of M2.
                commands_.push_back(
                    {ack.request_id, rx, rx, text, setting, ack.accepted, ack.why()});
            }
        }
        first = last < first ? rx : std::min(first, rx);
        last = std::max(last, rx);
        ++used;
        return true;
    } catch (const Error&) {
        ++unusable;
        return false;
    }
}

bool RigData::add_log_line(const std::string& line) {
    try {
        const Json record(line);
        if (!record.root()["log"].is_null())
            return false;
        return add(record.root()["rx"].number(), record.root()["msg"]);
    } catch (const Error&) {
        ++unusable;
        return false;
    }
}

bool RigData::add_frame(const std::string& text) {
    try {
        const Json frame(text);
        const std::string kind = frame.root()["ws"].text_or("");
        if (kind == "event")
            return add(frame.root()["rx"].number(), frame.root()["msg"]);
        bool added = false;
        if (kind == "data")
            for (const JsonNode& item : frame.root()["items"].items())
                added |= add(item["rx"].number(), item["msg"]);
        return added;
    } catch (const Error&) {
        ++unusable;
        return false;
    }
}

// The height at time t: on the line between two samples that are close together. Across a longer
// gap the last sample is held, so the twin never shows motion that was not measured.
std::optional<double> RigData::height_at(const Timeline<double>& samples, double t,
                                         double max_age) {
    auto [before, after] = samples.around(t);
    if (!before)
        return {};
    if (after && after->start - before->start <= DELAY_MS) {
        return before->value + (after->value - before->value) * (t - before->start) /
                                   (after->start - before->start);
    }
    if (t - before->start > max_age)
        return {};
    return before->value;
}

Heights RigData::heights_at(double t) const {
    Heights heights;
    heights.ball = height_at(heights_, t, NO_DATA_AFTER_MS);
    heights.hand = height_at(hands_, t, DELAY_MS);
    auto [status, next] = statuses_.around(t);
    if (!status || t - status->start > NO_DATA_AFTER_MS)
        return heights;
    heights.target = status->value.target;
    if (heights.target && next && next->value.target && next->start - status->start < 200)
        heights.target = *heights.target + (*next->value.target - *heights.target) *
                                               (t - status->start) / (next->start - status->start);
    if (status->value.state == "run" || status->value.state == "launch")
        heights.ghost = height_at(ghosts_, t, GHOST_HIDE_AFTER_MS);
    return heights;
}

View RigData::at(double t, bool replay) const {
    View view;
    view.replay = replay;
    if (last < first)
        return view;
    if (auto [status, next] = statuses_.around(t); status && t - status->start <= NO_DATA_AFTER_MS)
        view.status = status->value;
    const Heights heights = heights_at(t);
    view.ball = heights.ball;
    view.ghost = heights.ghost;
    view.no_data = !view.status && !view.ball;

    if (auto [mode, next] = hand_mode_.around(t); mode && t - mode->start <= HAND_MODE_AFTER_MS) {
        view.hand_mode = mode->value.on;
        if (!heights.hand)  // a hand missed in a picture or two has not gone
            view.hand_note = mode->value.note;
    }
    // A hand that has gone stays where it was seen last while it fades: no motion is made up.
    view.hand = height_at(hands_, t, DELAY_MS + HAND_FADES_MS);
    int seen = 0;
    for (int i = 0; i < HAND_LOOKS; ++i)
        seen += height_at(hands_, t - HAND_FADES_MS * i / HAND_LOOKS, DELAY_MS).has_value();
    view.hand_cover = double(seen) / HAND_LOOKS;

    const SentCommand* before = nullptr;
    for (const SentCommand& c : commands_) {
        const bool answered = c.answered_at >= 0 && c.answered_at <= t;
        auto state = c.time > t   ? CommandLine::UPCOMING
                     : !answered  ? CommandLine::SENT
                     : c.accepted ? CommandLine::ACCEPTED
                                  : CommandLine::REFUSED;
        auto refused = [](const SentCommand& sent) {
            return sent.answered_at >= 0 && !sent.accepted;
        };
        const bool goes_on =
            before && before->setting == c.setting && !refused(*before) && !refused(c) &&
            c.time - before->time < (before->text == c.text ? REPEATED_MS : STREAM_MS);
        view.commands.push_back(
            {state, (c.time - first) / 1000, (t - c.time) / 1000, c.text, c.reason, goes_on});
        before = &c;
    }
    return view;
}

void RigData::forget_before(double t) {
    heights_.forget_before(t);
    ghosts_.forget_before(t);
    hands_.forget_before(t);
    hand_mode_.forget_before(t);
    statuses_.forget_before(t);
    commands_.erase(std::remove_if(commands_.begin(), commands_.end(),
                                   [t](const SentCommand& c) { return c.time < t; }),
                    commands_.end());
}

void GatewayClock::arrived(double gateway_ms, double local_ms) {
    const double offset = local_ms - gateway_ms;
    while (!offsets_.empty() && offsets_.back().second >= offset)
        offsets_.pop_back();
    offsets_.push_back({local_ms, offset});
    while (offsets_.size() > 1 && offsets_.front().first < local_ms - 10000)
        offsets_.erase(offsets_.begin());
}

// --- Texts and colours ---------------------------------------------------------------------------

std::string View::title() const {
    if (!status)
        return "";
    std::string mode = status->mode;
    if (!mode.empty())
        mode[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(mode[0])));
    const bool moves = status->state == "run" || status->state == "launch";
    return mode + ", " + (moves ? status->state == "run" ? "running" : "launching" : status->state);
}

std::string View::task() const {
    switch (game_phase()) {
        case 0:
            return "Waiting for a player";
        case 1:
            return "Get ready";
        case 2:
            if (!status->game_zone)
                return "Playing";
            return format(status->game_in_zone.value_or(false) ? "Stay in zone %lld"
                                                               : "Move the ball to zone %lld",
                          *status->game_zone + 1);
        case 3:
            return "Paused";
        case 4:
            return "Game over";
        default:
            return "";
    }
}

std::string View::banner() const {
    if (no_data)
        return "No data";
    return fault() ? "Fault: " + status->fault : "";
}

int View::game_phase() const {
    if (!game())
        return -1;
    for (int i = 0; i < 5; ++i)
        if (status->game_phase == uc_enum_name(UC_ENUM_GAME_PHASE, i))
            return i;
    return 0;
}

unsigned View::strip_colour(int strip) const {
    return game() ? led_colour(game_phase(), status->game_zone.value_or(-9),
                               status->game_in_zone.value_or(false), strip)
                  : led_colour(-1, 0, false, strip);
}

}  // namespace m4
