#include "board.hpp"

#include "rig_log.hpp"

namespace m4 {

// --- What the board prints -----------------------------------------------------------------------
// The texts are the ones of modules/m3-control-firmware/src/firmware/rig/main.cpp.

namespace {

// Why the board ended a flight, and the contract's name for it. After any other reason it is idle.
constexpr const char* FAULTS[][2] = {{"kamera topu 0.2 saniye goremedi", "no_height"},
                                     {"M1'den ses kesildi", "fan_state_lost"},
                                     {"M1 ariza verdi", "m1_fault"},
                                     {"acil durdurma", "estop"},
                                     {"top 35 saniyede kalkmadi", "launch_failed"}};
// The board starts a movement of its own. A new target would end it.
constexpr const char* OWN_TESTS[] = {"OLCUM BASLADI", "KIYAS: ", "SINUS: ", "SINIR ARANIYOR"};

constexpr double LINE_EVERY_MS = 100;  // in flight
constexpr double RESTART_BACKSTEP_MS = 1000;

}  // namespace

BoardText::BoardText() {
    status.header = {"status", "m3", new_session_id(), 0};
    status.state = "idle";
}

bool BoardText::read(const std::string& line, double now) {
    auto says = [&](const char* words) {
        return line.find(words) != std::string::npos;
    };
    RigLine s;
    if (read_rig_line(line, s)) {
        const double printed = 1000 * s.time_s, half = LINE_EVERY_MS / 2;
        if (printed < clock_ - RESTART_BACKSTEP_MS)
            restarted();
        in_flight_lines_ = true;
        if (status.state != "launch")
            status.state = "run";  // also when the log was opened in the middle of a flight
        status.fault = "none";
        status.target = s.target;
        status.height = s.ball;
        status.wanted_rpm = throttle_of(s.wanted_us);
        status.bottom_rpm = throttle_of(s.applied_us);
        status.bottom_power = status.bottom_rpm / 6;  // as M1 works it out: 6000 is full power
        // The printed time is rounded to 0.1 s. The lines come every 100 ms, which is more exact:
        // the printed time only keeps that count in step.
        set_clock(std::clamp(clock_ + LINE_EVERY_MS, printed - half, printed + half), now);
        return true;
    }
    if (says("M3 FIRCASIZ MOTOR")) {  // the first line after power-up or a reset
        restarted();
        heard_ = now;
        return true;
    }
    if (says("KALKIS:") || says("TOP KALKTI")) {
        status.state = says("TOP KALKTI") ? "run" : "launch";
        status.fault = "none";
        target_cm = 0;
        own_test_ = false;
        wait(now);
        return true;
    }
    if (says("DURDU")) {
        stopped(line);
        wait(now);
        return true;
    }
    if (const size_t start = line.find("KAMERA: "); start != std::string::npos) {
        int heights = 0, with_ball = 0;
        double ball_cm = 0;
        if (std::sscanf(line.c_str() + start,
                        "KAMERA: saniyede %d yukseklik, %d tanesinde top var, top %lf cm", &heights,
                        &with_ball, &ball_cm) != 3)
            return false;  // damaged on the way
        status.height.reset();
        if (with_ball > 0)
            status.height = 10 * ball_cm;
        for (const char* state : {"idle", "launch", "run", "fault"})
            if (says(format("| M3: %s |", state).c_str()))
                status.state = state;
        if (status.state != "fault")
            status.fault = "none";
        else if (status.fault == "none")
            status.fault = "power_up";
        knob_ = says("| mod dugme");
        wait(now);
        return true;
    }
    if (const size_t start = line.find("HEDEF "); start != std::string::npos) {
        std::sscanf(line.c_str() + start, "HEDEF %d cm", &target_cm);
        return false;
    }
    const bool by_hand = says("MOD EL"), by_knob = says("MOD DUGME");
    bool by_test = false;
    for (const char* words : OWN_TESTS)
        by_test |= says(words);
    if (by_hand || by_knob || by_test) {
        knob_ = by_knob;
        own_test_ = by_test;
        target_cm = 0;  // the knob or the test moves it
    }
    return false;
}

void BoardText::stopped(const std::string& line) {
    in_flight_lines_ = false;
    status.state = "idle";
    status.fault = "none";
    for (auto [words, fault] : FAULTS) {
        if (line.find(words) == std::string::npos)
            continue;
        status.state = "fault";
        status.fault = fault;
    }
    status.target.reset();
    status.wanted_rpm.reset();
    status.bottom_rpm = status.bottom_power = 0;
    ++stops;
}

void BoardText::restarted() {
    stopped("");
    status.height.reset();
    status.state = "fault";
    status.fault = "power_up";
    status.header.session = new_session_id();
    status.header.t_ms = 0;
    clock_ = 0;
    knob_ = false;
}

void BoardText::wait(double now) {
    set_clock(in_flight_lines_ ? clock_ : clock_ + now - heard_, now);
}

void BoardText::set_clock(double board_ms, double now) {
    clock_ = board_ms;
    heard_ = now;
    status.header.t_ms = std::max(status.header.t_ms + 1, rounded(clock_));
}

GrowingFile::GrowingFile(const fs::path& path) : file_(path, std::ios::binary) {
    if (!file_)
        throw Error("cannot read " + path.u8string());
}

std::vector<std::string> GrowingFile::new_lines() {
    std::vector<std::string> lines;
    char block[4096];
    do {
        // It may have been at the end, and the file has grown since. Windows looks again only after
        // the seek.
        file_.clear();
        file_.seekg(0, std::ios::cur);
        file_.read(block, sizeof block);
        for (std::streamsize i = 0; i < file_.gcount(); ++i) {
            if (block[i] != '\n') {
                begun_ += block[i];
                continue;
            }
            lines.push_back(begun_);
            begun_.clear();
        }
    } while (file_.gcount() == sizeof block);
    return lines;
}

// --- The board's place in the network ------------------------------------------------------------

namespace {

constexpr double REPEAT_MS = 500;               // while the board may be silent
constexpr double SILENT_AFTER_MS = 4000;        // longer than its longest pause, 3 s
constexpr int LOWEST_CM = 15, HIGHEST_CM = 80;  // the targets that the board takes
// The board confirms a target within about 20 ms ("HEDEF 52 cm") and follows it at 1 cm in 100 ms,
// so more than one every 50 ms has no use.
constexpr double TARGET_EVERY_MS = 50, ANSWER_MS = 150, LATER_MS = 1000;
constexpr int TRIES = 3;
constexpr double STOP_EVERY_MS = 100, STOP_GIVEN_UP_MS = 2000;

const char* const HERE = "127.0.0.1";

}  // namespace

BoardProgram::BoardProgram(const Config& config, const fs::path& log, const fs::path& port)
    : config_(config), log_(log), socket_(HERE, config.control_board_port) {
    if (!port.empty()) {
        // "in": the port must be there already, no file is made in its place.
        port_.open(port, std::ios::in | std::ios::out | std::ios::binary);
        if (!port_)
            throw Error("cannot write to " + port.u8string());
    }
    for (const std::string& line : log_.new_lines())  // what the board has said so far
        board_.read(line, 0);
}

void BoardProgram::run(const std::atomic<bool>& stop) {
    log("INFO",
        format("control board over USB: status to the gateway and M4, port %d for targets%s",
               port(), port_.is_open() ? "" : " (only watching, no --port)"));
    const auto start = Clock::now();
    auto clock = [start] {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    };
    std::string datagram;
    while (!stop) {
        const double now = clock();
        for (const std::string& line : log_.new_lines()) {
            heard_ = now;
            if (board_.read(line, now))
                send_status(now);
        }
        if (board_.may_be_silent() && now - sent_ >= REPEAT_MS && now - heard_ < SILENT_AFTER_MS) {
            board_.wait(now);
            send_status(now);
        }
        pass_target_on(now);
        pass_stop_on(now);
        if (socket_.receive(datagram, 5))
            answer(datagram, clock());
    }
}

void BoardProgram::send_status(double now) {
    const std::string message = write_status(board_.status);
    socket_.send(message, config_.gateway_host, config_.gateway_port);
    socket_.send(message, HERE, config_.trajectory_port);
    socket_.send(message, HERE, config_.model_port);
    sent_ = now;
}

void BoardProgram::reply(const Command& command, const std::string& reason) {
    socket_.send(
        write_board_ack(board_.status.header.session, board_.status.header.t_ms, command, reason),
        config_.gateway_host, config_.gateway_port);
}

void BoardProgram::answer(const std::string& datagram, double now) {
    try {
        const Json message(datagram);
        if (read_header(message).type == "target_points") {
            // The last one, 200 ms ahead: that makes up for a part of the board's delay.
            const std::vector<TargetPoint> points = read_target_points(message);
            if (!points.empty())
                wanted_cm_ =
                    std::clamp(int(rounded(points.back().height / 10)), LOWEST_CM, HIGHEST_CM);
            return;
        }
        const Command command = read_command(message);
        if (command.cmd == "stop" && port_.is_open()) {
            stop_ = command;
            stops_before_ = board_.stops;
            stop_asked_ = now;
            stop_typed_ = -1e9;
        } else if (command.cmd == "mode") {
            const std::string mode = std::get<std::string>(command.value);
            const bool known = mode == "hold" || mode == "wave";
            if (known)
                board_.status.mode = mode;
            reply(command, known ? "ok" : "wrong_mode");  // the rig's firmware has no game
        } else if (command.cmd == "set") {
            reply(command, "read_only");  // the rig's gains and limits are set in the firmware
        } else {
            reply(command, "unknown_command");  // Start and Reset: with the button at the rig
        }
    } catch (const std::exception& error) {
        log("WARNING", std::string("dropped a datagram: ") + error.what());
    }
}

void BoardProgram::pass_target_on(double now) {
    if (!port_.is_open() || !wanted_cm_ || !board_.takes_targets() ||
        wanted_cm_ == board_.target_cm) {
        tries_ = 0;
        return;
    }
    if (now - typed_ < (tries_ == 0 ? TARGET_EVERY_MS : tries_ < TRIES ? ANSWER_MS : LATER_MS))
        return;
    if (tries_ == TRIES)
        log("WARNING", "the board does not confirm the targets (is the knob in use? \"mod el\")");
    type(format("hedef %d", wanted_cm_));
    typed_ = now;
    ++tries_;
}

// The answer goes out when the board has said that the motor is off, not before. The gateway shows
// the command as unconfirmed after 500 ms; the board is asked on for a while.
void BoardProgram::pass_stop_on(double now) {
    if (!stop_)
        return;
    if (board_.stops != stops_before_) {
        reply(*stop_, "ok");
        stop_.reset();
    } else if (now - stop_asked_ > STOP_GIVEN_UP_MS) {
        log("WARNING", "the board has not confirmed the stop");
        stop_.reset();
    } else if (now - stop_typed_ >= STOP_EVERY_MS) {
        type("dur");
        stop_typed_ = now;
    }
}

void BoardProgram::type(const std::string& words) {
    // In one piece: the camera program writes its frames to the same port. The line break in front
    // ends whatever the board has read from those.
    port_ << "\n" + words + "\n" << std::flush;
    if (port_)
        return;
    log("ERROR", "the board's port is gone: targets and Stop are no longer passed on");
    port_.close();
}

}  // namespace m4
