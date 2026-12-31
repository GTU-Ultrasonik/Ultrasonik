#include "programs.hpp"

namespace m4 {

// --- Trajectory program --------------------------------------------------------------------------

namespace {

double ms_since(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

}  // namespace

TrajectoryProgram::TrajectoryProgram(const Config& config)
    : config_(config),
      model_(load_model_or_builtin(config.model_file, model_found_)),
      trajectory_(config, model_),
      socket_(config.trajectory_host, config.trajectory_port),
      board_host_(config.control_board_host == "auto" ? "" : config.control_board_host) {}

void TrajectoryProgram::run(const std::atomic<bool>& stop) {
    log("INFO",
        format("trajectory program: listening on port %d, targets to %s port %d", port(),
               board_host_.empty() ? "the address of the board's status," : board_host_.c_str(),
               config_.control_board_port));
    const auto start = Clock::now();
    const double period = 1000 / config_.send_rate_hz;
    double next = 0;  // time of the next message (ms)
    std::string datagram, sender;
    while (!stop) {
        double now = ms_since(start);
        if (now >= next) {
            send_targets(static_cast<long long>(now));
            next += period;
            if (now > next + period)
                next = now;  // the computer was asleep: do not send a burst
        } else if (socket_.receive(datagram, next - now, &sender)) {
            // sleeps until a command or the next message
            answer(datagram, sender, ms_since(start) / 1000);
        }
    }
    log("INFO",
        format("trajectory program stopped: %d messages sent, %d commands accepted, %d refused",
               sent, accepted, refused));
}

void TrajectoryProgram::send_targets(long long t_ms) {
    std::vector<TargetPoint> points;
    for (int ahead = 0; ahead <= config_.horizon_ms; ahead += config_.point_interval_ms) {
        points.push_back(trajectory_.point((t_ms + ahead) / 1000.0));
        points.back().t_ms = t_ms + ahead;
    }
    const std::string message = write_target_points(session_, t_ms, points);
    if (!board_host_.empty())
        socket_.send(message, board_host_, config_.control_board_port);
    socket_.send(message, config_.gateway_host, config_.gateway_port);  // the dashboard draws them
    ++sent;
    trajectory_.forget_before(t_ms / 1000.0 - 5);
}

Decision carry_out(Trajectory& trajectory, double now_s, const Command& command) {
    Decision decision{false, {}, command.detail};
    if (command.problem.empty())
        decision = trajectory.request(now_s, command.parameter, command.value);
    if (!decision.accepted)
        decision.applied = trajectory.value_of(command.parameter);
    return decision;
}

void TrajectoryProgram::answer(const std::string& datagram, const std::string& sender,
                               double now_s) {
    try {
        const Json message(datagram);
        // The control board's status comes here too. M4 only takes its address from it, when the
        // board's address is "auto": the board gets it from the network's DHCP. While a game is
        // played the board does not use the targets, so they simply go on.
        const Header header = read_header(message);
        if (header.type == "status") {
            if (config_.control_board_host == "auto" && header.src == "m3" &&
                sender != board_host_) {
                log("INFO", "control board at " + sender + ": targets go there now");
                board_host_ = sender;
            }
            return;
        }
        const Command command = read_command(message);
        const bool repeated = last_command_.header.session == command.header.session &&
                              last_command_.request_id == command.request_id &&
                              !last_command_.cmd.empty();
        if (!repeated) {
            last_command_ = command;
            last_decision_ = carry_out(trajectory_, now_s, command);
            ++(last_decision_.accepted ? accepted : refused);
            log("INFO",
                command.parameter + " = " + show(command.value) +
                    (last_decision_.accepted ? " accepted" : " refused: " + last_decision_.reason));
        }
        socket_.send(write_ack(session_, static_cast<long long>(now_s * 1000), last_command_,
                               last_decision_),
                     config_.gateway_host, config_.gateway_port);
    } catch (const Error& error) {
        log("WARNING", std::string("dropped a datagram: ") + error.what());
    }
}

// --- Model program -------------------------------------------------------------------------------

ModelProgram::ModelProgram(const Config& config)
    : config_(config),
      ghost_(config, load_model_or_builtin(config.model_file, model_found_)),
      socket_(config.model_host, config.model_port) {
    if (!model_found_)
        log("WARNING", "no ghost ball is sent without a model parameter file");
}

void ModelProgram::run(const std::atomic<bool>& stop) {
    log("INFO", format("model program: listening on port %d, heights to %s:%d", port(),
                       config_.gateway_host.c_str(), config_.gateway_port));
    // The contract wants 30 heights a second. A board that reports less often (over USB ten times)
    // leaves gaps; the model flies on in between.
    constexpr double PERIOD = 1000.0 / 30;
    const auto start = Clock::now();
    double heard = 0;                  // when the last status came (ms)
    double next = 0, last_before = 0;  // when to send a height in between, and the last such time
    Header before;                     // of that status
    std::string datagram;
    auto send = [&](double height, bool restarted) {
        socket_.send(write_model_height(session_, static_cast<long long>(ms_since(start)), height,
                                        restarted),
                     config_.gateway_host, config_.gateway_port);
        ++sent;
    };
    while (!stop) {
        const double now = ms_since(start);
        if (next < last_before && now >= next) {
            if (auto height = ghost_.ahead((now - heard) / 1000))
                send(*height, false);
            next += PERIOD;
        }
        if (!socket_.receive(datagram, next < last_before ? std::min(next - now, 50.0) : 50))
            continue;
        try {
            const Status status = read_status(Json(datagram));
            ++received;
            if (!model_found_)
                continue;
            const int restarts = ghost_.restarts;
            if (auto height = ghost_.update(status))
                send(*height, ghost_.restarts != restarts);
            // The next status is expected as long after this one as this one came after the last.
            const double period = double(status.header.t_ms - before.t_ms);
            before = status.header;
            heard = ms_since(start);
            next = heard + PERIOD;
            last_before = period < 1000 * config_.restart_after_s ? heard + period - PERIOD / 2 : 0;
        } catch (const Error& error) {
            log("WARNING", std::string("dropped a datagram: ") + error.what());
        }
    }
    log("INFO",
        format("model program stopped: %d status messages, %d heights sent", received, sent));
}

}  // namespace m4
