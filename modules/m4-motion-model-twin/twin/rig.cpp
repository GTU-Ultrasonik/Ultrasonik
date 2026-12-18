#include "rig.hpp"

#include "led_colour.hpp"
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
        return found->second;
    };
    constexpr unsigned METAL = 0x8a929c, PRINTED = 0x3b4450, HOUSING = 0x20252c, WOOD = 0x6d5a45,
                       GLASS = 0xd6efff;
    std::vector<Part> parts;
    auto add = [&](const char* name, Shape shape, Point centre, Point size, unsigned colour) {
        parts.push_back({name, shape, centre, size, colour});
    };

    // From the tube downwards: grille, flow straightener, plenum, bottom blower, base.
    const double tube = d("tube.length");
    const double outer = d("tube.outer_diameter");
    const double inner = d("tube.inner_diameter");
    double top = 0;  // upper side of the next part
    auto below = [&](const char* name, Shape shape, Point size, unsigned colour) {
        add(name, shape, {0, top - size.y / 2, 0}, size, colour);
        top -= size.y;
    };
    below("bottom-grille", Shape::CYLINDER, {outer, d("bottom_grille.thickness"), outer}, METAL);
    below("straightener", Shape::CYLINDER, {outer, d("straightener.length"), outer}, PRINTED);
    below("plenum", Shape::BOX, {d("plenum.width"), d("plenum.height"), d("plenum.depth")},
          PRINTED);
    const double blower = d("bottom_blower.diameter");
    below("bottom-blower", Shape::WHEEL, {blower, blower, d("bottom_blower.width")}, HOUSING);
    const double base_top = top;
    below("base", Shape::BOX, {d("base.width"), d("base.thickness"), d("base.depth")}, WOOD);
    parts.back().centre.x = d("base.width") / 2 - d("plenum.width");

    // Above the tube: grille and top blower.
    const double grille = d("top_grille.thickness"), top_blower = d("top_blower.diameter");
    add("top-grille", Shape::CYLINDER, {0, tube + grille / 2, 0}, {outer, grille, outer}, METAL);
    add("top-blower", Shape::WHEEL,
        {0, tube + grille + d("top_blower.gap_above_grille") + top_blower / 2, 0},
        {top_blower, top_blower, d("top_blower.width")}, HOUSING);

    // The board beside the tube with the LED strips of the zone game.
    const double board_left = d("column.distance_beside_axis"), board_front = d("column.depth") / 2;
    add("board", Shape::BOX,
        {board_left + d("column.width") / 2, base_top + d("column.height") / 2, 0},
        {d("column.width"), d("column.height"), d("column.depth")}, WOOD);
    const int strips = static_cast<int>(d("led.strips"));
    const int leds = static_cast<int>(d("led.strip_leds"));
    const double lowest = d("led.lowest_strip_height"), highest = d("led.highest_strip_height");
    const double size = d("led.size"), pitch = d("led.pitch"), first = d("led.first_distance");
    for (int strip = 0; strip < strips; ++strip) {
        const double y = lowest + (highest - lowest) * strip / (strips - 1);
        const double length = (leds - 1) * pitch;
        add("strip", Shape::BOX, {first + length / 2, y, board_front + 1},
            {length + size + 4, size + 4, 2}, 0x0c0e11);
        for (int led = 0; led < leds; ++led)
            add("led", Shape::BOX, {first + led * pitch, y, board_front + 3}, {size, size, 2}, 0);
    }

    // What moves: both balls and the target ring. They are drawn at the heights of the messages.
    const double ball = d("ball.diameter");
    add("target", Shape::RING, {}, {outer + 14, 4.4, outer + 14}, 0xffffff);
    add("ball", Shape::SPHERE, {}, {ball, ball, ball}, 0xff8a1f);
    add("ghost", Shape::SPHERE, {}, {ball, ball, ball}, 0x4fb3ff);

    // The glass comes last, because one sees through it.
    for (int mark = 1; mark <= static_cast<int>(d("marks.count")); ++mark) {
        add("mark", Shape::RING, {0, mark * d("marks.spacing"), 0},
            {outer + 2, d("marks.band_height"), outer + 2}, 0xffd447);
    }
    add("tube-inner", Shape::CYLINDER, {0, tube / 2, 0}, {inner, tube, inner}, GLASS);
    add("tube-outer", Shape::CYLINDER, {0, tube / 2, 0}, {outer, tube, outer}, GLASS);
    return parts;
}

// --- Messages over time --------------------------------------------------------------------------

namespace {

constexpr double NO_DATA_AFTER_MS = 3000, GHOST_HIDE_AFTER_MS = 500, RESTART_BACKSTEP_MS = 1000;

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
            if (auto height = read_height(message))
                heights_.add(rx, *height);
        } else if (type == "status") {
            statuses_.add(rx, read_status(message));
        } else if (type == "model_height") {
            if (auto height = read_model_height(message))
                ghosts_.add(rx, *height);
        } else if (type == "command") {
            const Command c = read_command(message);
            commands_.push_back(
                {c.request_id, rx, -1, line_of(c.cmd, c.parameter, c.value), false, ""});
        } else if (type == "ack") {
            const Ack ack = read_ack(message);
            auto c =
                std::find_if(commands_.rbegin(), commands_.rend(),
                             [&](const SentCommand& sent) { return sent.id == ack.request_id; });
            if (c == commands_.rend()) {  // browsers see only the answer, not the command
                commands_.push_back(
                    {ack.request_id, rx, -1,
                     line_of(ack.cmd, ack.parameter, ack.accepted ? ack.applied : Value()), false,
                     ""});
                c = commands_.rbegin();
            }
            if (c->answered_at < 0) {
                c->answered_at = rx;
                c->accepted = ack.accepted;
                c->reason = ack.why();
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

View RigData::at(double t, bool replay) const {
    View view;
    view.replay = replay;
    if (last < first)
        return view;
    if (auto [status, next] = statuses_.around(t); status && t - status->start <= NO_DATA_AFTER_MS)
        view.status = status->value;
    view.ball = height_at(heights_, t, NO_DATA_AFTER_MS);
    if (view.status && (view.status->state == "run" || view.status->state == "launch"))
        view.ghost = height_at(ghosts_, t, GHOST_HIDE_AFTER_MS);
    view.no_data = !view.status && !view.ball;

    auto next = std::find_if(commands_.begin(), commands_.end(),
                             [t](const SentCommand& c) { return c.time > t; }) -
                commands_.begin();
    for (auto i = std::max<std::ptrdiff_t>(0, next - 4);
         i < std::min<std::ptrdiff_t>(commands_.size(), next + 3); ++i) {
        const SentCommand& c = commands_[i];
        const bool answered = c.answered_at >= 0 && c.answered_at <= t;
        auto state = i >= next    ? CommandLine::UPCOMING
                     : !answered  ? CommandLine::SENT
                     : c.accepted ? CommandLine::ACCEPTED
                                  : CommandLine::REFUSED;
        view.commands.push_back(
            {state, (c.time - first) / 1000, (t - c.time) / 1000, c.text, c.reason});
    }
    return view;
}

void RigData::forget_before(double t) {
    heights_.forget_before(t);
    ghosts_.forget_before(t);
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

std::vector<std::pair<std::string, std::string>> View::rows() const {
    auto cm = [](const std::optional<double>& mm) {
        return mm ? format("%.1f cm", *mm / 10) : std::string("-");
    };
    std::string played = "off";
    if (game()) {
        played = status->game_phase.value_or("on");
        if (status->game_score)
            played += format(", score %lld", *status->game_score);
        if (status->game_zone && played.rfind("playing", 0) == 0) {
            played += format(", zone %lld%s", *status->game_zone + 1,
                             status->game_in_zone.value_or(false) ? " (in)" : "");
        }
    }
    return {{"Ball height", cm(ball)},
            {"Ghost ball", cm(ghost)},
            {"Model gap", ball && ghost ? format("%.0f mm", std::fabs(*ghost - *ball)) : "-"},
            {"Target", cm(status ? status->target : std::nullopt)},
            {"Bottom blower", status ? format("%.0f rpm", status->bottom_rpm) : "-"},
            {"Top blower", status ? format("%.0f %%", status->top_power / 10) : "-"},
            {"Game", played}};
}

std::string View::banner() const {
    if (no_data)
        return "NO DATA";
    if (!fault())
        return "";
    return "FAULT: " + status->fault;
}

unsigned View::strip_colour(int strip) const {
    int phase = game() ? 0 : -1;
    for (int i = 0; game() && i < 5; ++i)
        if (status->game_phase == uc_enum_name(UC_ENUM_GAME_PHASE, i))
            phase = i;
    return game() ? led_colour(phase, status->game_zone.value_or(-9),
                               status->game_in_zone.value_or(false), strip)
                  : led_colour(-1, 0, false, strip);
}

}  // namespace m4
