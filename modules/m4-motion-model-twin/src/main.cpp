// The m4 program. Every part of M4 is started from here:  m4 COMMAND [options]
#include <csignal>
#include <iostream>
#include <memory>
#include <thread>

#include "board.hpp"
#include "rig_log.hpp"
#include "simulation.hpp"

using namespace m4;

namespace {

const char* const HELP = R"(m4 COMMAND [options]

Programs of a session (stop with Ctrl+C):
  trajectory               receives commands, sends target_points 30 times a second
  model                    receives status, sends model_height (the ghost ball)
  board LOG [--port PORT]  the rig's control board over USB instead of Wi-Fi: sends status from the log
                           that scripts/rig/start_rig.sh records; with PORT (/dev/ttyUSB0) it also
                           passes the targets and the dashboard's Stop on to the board

Model:
  fit [--dataset FILE] [--out FILE] [--holdout N]
                           fits the model to a characterization dataset, writes the model file
                           (default data/model_parameters.json)
  rig-log LOG... [--out FILE] [--run SECONDS]
                           turns the good flights of the rig's logs into a dataset (default
                           data/rig_dataset.csv), cut into runs of 5 s
                           (then: fit --dataset data/rig_dataset.csv --out config/rig_model.json)
  demo-data                synthetic dataset -> fit -> synthetic session, all in data/

Demo:
  scenario [FILE] [--watch] [--out FILE] [--result FILE]
                           flies a scenario file (default demo/scenario_easy.toml) for the 3D twin (m4_twin);
                           --watch flies it again every time the file is saved

Stand-ins for the other modules:
  send SETTING VALUE       sends one command to the trajectory program, prints the answer
  receive [--log FILE]     receives target_points, prints rate, gaps and targets every second

Options of every command:  --config FILE   --model-file FILE   --duration SECONDS
)";

// The programs of a session do not read this one: a fit of synthetic data must not take the place
// of the rig's model (config/m4.toml, parameter_file).
const fs::path FITTED_MODEL = MODULE_DIR / "data" / "model_parameters.json";

std::atomic<bool> stop{false};

struct Arguments {
    std::vector<std::string> words;
    std::map<std::string, std::string> options;

    Arguments(int count, char** values) {
        const std::vector<std::string> known{"--config", "--model-file", "--duration", "--dataset",
                                             "--out",    "--holdout",    "--result",   "--log",
                                             "--run",    "--port"};
        for (int i = 1; i < count; ++i) {
            std::string word = values[i];
            if (word == "--watch")
                options[word] = "yes";
            else if (word.rfind("--", 0) != 0)
                words.push_back(word);
            else if (std::find(known.begin(), known.end(), word) == known.end())
                throw Error("unknown option " + word);
            else if (++i == count)
                throw Error(word + " needs a value");
            else
                options[word] = values[i];
        }
    }
    bool has(const std::string& name) const { return options.count(name) > 0; }
    fs::path path(const std::string& name, const fs::path& otherwise) const {
        return has(name) ? fs::u8path(options.at(name)) : otherwise;
    }
    double number(const std::string& name, double otherwise) const {
        double x = otherwise;
        if (has(name) && !to_number(parse_number(options.at(name)).value_or(Value()), x))
            throw Error(name + " must be a number");
        return x;
    }
};

// Runs a program until Ctrl+C or until --duration has passed.
template <class Program, class... Inputs>
void run_program(const Arguments& arguments, const Inputs&... inputs) {
    Program program(inputs...);
    std::thread timer;
    if (arguments.has("--duration")) {
        timer = std::thread([seconds = arguments.number("--duration", 0)] {
            auto end = Clock::now() + std::chrono::duration<double>(seconds);
            while (!stop && Clock::now() < end)
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            stop = true;
        });
    }
    program.run(stop);
    if (timer.joinable())
        timer.join();
}

Model fit_and_save(const fs::path& dataset, const fs::path& out, int every, double delay_s) {
    const auto runs = read_dataset(dataset);
    std::vector<Run> training, holdout;
    split_holdout(runs, every, training, holdout);
    const auto started = Clock::now();
    const FitResult fit = fit_model(training, delay_s);
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();

    std::cout << format("dataset: %s (%d runs, %d kept back), fitted in %.0f ms\n",
                        dataset.filename().u8string().c_str(), int(runs.size()),
                        int(holdout.size()), ms);
    for (const auto& field : MODEL_FIELDS) {
        std::cout << format("  %-24s %10.3f   (%s)", field.name, fit.model.*field.value,
                            fit.has(field.name) ? "fitted" : "start value");
        if (auto error = fit.relative_error.find(field.name); error != fit.relative_error.end())
            std::cout << format("   +-%.2f %%", 100 * error->second);
        std::cout << '\n';
    }
    std::cout << format(
        "  height error %.2f mm RMS, measurement noise %.2f mm (ratio %.1f, about 1 when the rig "
        "follows the model)\n",
        fit.height_rms, fit.height_noise, fit.mismatch());
    for (auto& note : fit.notes)
        std::cout << "  note: " << note << '\n';
    if (!holdout.empty()) {
        std::cout << format(
            "  prediction on the runs kept back: %.1f mm RMS over 2 s (limit 50 mm)\n",
            prediction_error(fit.model, holdout, delay_s));
    }
    save_model(out, fit.model, "fit of " + dataset.filename().u8string(), fit.json());
    std::cout << "wrote " << out.u8string() << '\n';
    return fit.model;
}

void convert_rig_logs(const Arguments& arguments) {
    std::vector<Run> runs;
    for (size_t i = 1; i < arguments.words.size(); ++i) {
        const fs::path log = fs::u8path(arguments.words[i]);
        const std::string name = log.filename().u8string();
        const auto flights = read_rig_log(log, arguments.number("--run", 5));
        if (flights.empty())
            std::cout << name << ": no flight\n";
        for (const RigFlight& flight : flights) {
            if (!flight.problem.empty()) {
                std::cout << name << ": left out, " << flight.problem << '\n';
                continue;
            }
            std::cout << name << ": " << flight.runs.size() << " runs\n";
            for (const Run& run : flight.runs) {
                runs.push_back(run);
                runs.back().number = static_cast<int>(runs.size());
            }
        }
    }
    if (runs.empty())
        throw Error("no usable flight; usage: m4 rig-log LOG... [--out FILE] [--run SECONDS]");
    const fs::path out = arguments.path("--out", MODULE_DIR / "data" / "rig_dataset.csv");
    write_dataset(out, runs);
    std::cout << "wrote " << out.u8string() << " (" << runs.size() << " runs)\n";
}

void make_demo_data(const Config& config) {
    const fs::path data = MODULE_DIR / "data";
    write_dataset(data / "synthetic_dataset.csv", characterize(SYNTHETIC_RIG, config.rig));
    const Model model = fit_and_save(data / "synthetic_dataset.csv", FITTED_MODEL, 3, 0);
    Flight flight;
    flight.duration_s = 75;
    flight.noise_mm = 1;
    flight.seed = 396;
    flight.fault_at_s = 72;
    flight.from_grille = flight.record = true;
    auto text = [](const char* mode) {
        return Value(std::string(mode));
    };
    flight.changes = {{6, "centre", 600.0},
                      {10, "frequency", 0.2},
                      {12, "mode", text("sine")},
                      {30, "frequency", 0.3},
                      {40, "mode", text("asymmetric")},
                      {41, "rise_fall_ratio", 0.5},
                      {42, "lower_amplitude", 60.0},
                      {60, "mode", text("hold")},
                      {66, "centre", 400.0}};
    write_session(data / "synthetic_session.jsonl",
                  simulate(config, model, SYNTHETIC_RIG, flight).session);
    std::cout << "wrote " << (data / "synthetic_session.jsonl").u8string()
              << " (m4_twin FILE shows it)\n";
}

int fly_scenario(const Config& config, const Arguments& arguments) {
    const fs::path file = arguments.words.size() > 1 ? fs::u8path(arguments.words[1])
                                                     : MODULE_DIR / "demo" / "scenario_easy.toml";
    const fs::path out =
        arguments.path("--out", MODULE_DIR / "demo" / "sessions" / "last_scenario.jsonl");
    std::vector<fs::path> watched{file};

    auto fly = [&] {
        try {
            const Flight flight = load_scenario(file);
            watched = {file, flight.model_file};
            bool found;
            const Model model = load_model_or_builtin(flight.model_file, found);
            const FlightResult result = simulate(config, model, SYNTHETIC_RIG, flight);
            const std::string text = "Model: " +
                                     (found ? flight.model_file.u8string()
                                            : "built-in values (file missing or not usable)") +
                                     "\n" + summary(flight, result);
            write_session(out, result.session);
            write_file(arguments.path("--result", MODULE_DIR / "data" / "scenario_result.txt"),
                       text);
            std::cout << text << "Session: " << out.u8string() << "\n(m4_twin shows it)"
                      << std::endl;
            return true;
        } catch (const Error& error) {
            std::cerr << "Cannot fly the scenario: " << error.what() << std::endl;
            return false;
        }
    };
    auto stamps = [&] {
        std::vector<fs::file_time_type> times;
        std::error_code missing;
        for (auto& path : watched)
            times.push_back(fs::last_write_time(path, missing));
        return times;
    };

    const bool flown = fly();
    if (!arguments.has("--watch"))
        return flown ? 0 : 1;
    std::cout << "\nWatching " << file.filename().u8string() << " for changes (Ctrl+C to stop)."
              << std::endl;
    for (auto seen = stamps(); !stop; std::this_thread::sleep_for(std::chrono::milliseconds(300))) {
        if (stamps() == seen)
            continue;
        std::cout << "\n--- file saved, flying again ---" << std::endl;
        fly();
        seen = stamps();
    }
    return 0;
}

int send_command(const Config& config, const Arguments& arguments) {
    if (arguments.words.size() != 3)
        throw Error("usage: m4 send SETTING VALUE");
    const std::string &setting = arguments.words[1], &value = arguments.words[2];
    std::unique_ptr<UdpSocket> socket;
    try {
        // The answer goes to the gateway's port, so the gateway must not be running.
        socket = std::make_unique<UdpSocket>(config.gateway_host, config.gateway_port);
    } catch (const Error&) {
        throw Error(
            format("port %d is in use: the gateway is running, so send the setting from "
                   "the dashboard or the phone app",
                   config.gateway_port));
    }
    const long long request = 1;
    socket->send(write_command(new_session_id(), 0, request, setting,
                               parse_number(value).value_or(Value(value))),
                 config.trajectory_host, config.trajectory_port);
    // Copies of target_points for the dashboard come to the same port: wait for the answer.
    const auto deadline = Clock::now() + std::chrono::milliseconds(500);
    std::string datagram;
    while (Clock::now() < deadline) {
        const double left =
            std::chrono::duration<double, std::milli>(deadline - Clock::now()).count();
        if (!socket->receive(datagram, left))
            break;
        const Json message(datagram);
        if (read_header(message).type != "ack")
            continue;
        const Ack ack = read_ack(message);
        if (ack.request_id != request)
            continue;
        const bool shown = !std::holds_alternative<std::monostate>(ack.applied);
        std::cout << (ack.accepted
                          ? "accepted: " + setting + " = " + (shown ? show(ack.applied) : value)
                          : "refused: " + ack.why())
                  << '\n';
        return ack.accepted ? 0 : 1;
    }
    std::cout << "no answer within 500 ms (is the trajectory program running?)\n";
    return 2;
}

void receive_targets(const Config& config, const Arguments& arguments) {
    const bool automatic = config.control_board_host == "auto";
    UdpSocket socket(automatic ? "127.0.0.1" : config.control_board_host,
                     config.control_board_port);
    std::cout << "listening for target_points on port " << socket.port() << std::endl;
    const auto start = Clock::now();
    const double duration_ms = 1000 * arguments.number("--duration", 1e9);
    std::string datagram, log_text;
    double last = -1, gap = 0, next_line = 1000, next_status = 0;
    int count = 0;
    while (!stop) {
        const bool came = socket.receive(datagram, 50);
        const double now = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        if (now > duration_ms)
            break;
        if (automatic && now >= next_status) {
            // As the board does: its status tells the trajectory program where the targets go.
            const bool any = config.trajectory_host == "0.0.0.0";
            socket.send(write_status(Status{}), any ? "127.0.0.1" : config.trajectory_host,
                        config.trajectory_port);
            next_status = now + 1000;
        }
        if (came) {
            const auto points = read_target_points(Json(datagram));
            if (last >= 0)
                gap = std::max(gap, now - last);
            last = now;
            ++count;
            if (arguments.has("--log"))
                log_text += datagram + "\n";
            if (now >= next_line) {
                std::cout << format(
                    "%3d messages/s | largest gap %5.1f ms | target %7.2f -> %7.2f mm | "
                    "feed-forward %+d rpm\n",
                    count, gap, points.front().height, points.back().height,
                    points.front().feed_forward);
            }
        } else if (now >= next_line && count == 0) {
            std::cout << "no messages in the last second\n";
        }
        if (now >= next_line && (came || count == 0)) {
            next_line += 1000;
            count = 0;
            gap = 0;
            std::cout.flush();
        }
    }
    if (arguments.has("--log"))
        write_file(arguments.path("--log", ""), log_text);
}

}  // namespace

int main(int count, char** values) {
    std::signal(SIGINT, [](int) { stop = true; });
    std::signal(SIGTERM, [](int) { stop = true; });
    try {
        const Arguments arguments(count, values);
        const std::string command = arguments.words.empty() ? "" : arguments.words[0];
        if (command.empty() || command == "help") {
            std::cout << HELP;
            return command.empty() ? 1 : 0;
        }
        Config config = load_config(arguments.path("--config", MODULE_DIR / "config" / "m4.toml"));
        config.model_file = arguments.path("--model-file", config.model_file);

        if (command == "trajectory") {
            run_program<TrajectoryProgram>(arguments, config);
        } else if (command == "model") {
            run_program<ModelProgram>(arguments, config);
        } else if (command == "board") {
            if (arguments.words.size() != 2)
                throw Error("usage: m4 board LOG [--port PORT]");
            run_program<BoardProgram>(arguments, config, fs::u8path(arguments.words[1]),
                                      arguments.path("--port", ""));
        } else if (command == "fit") {
            fit_and_save(arguments.path("--dataset", MODULE_DIR / "data" / "synthetic_dataset.csv"),
                         arguments.path("--out", FITTED_MODEL),
                         static_cast<int>(arguments.number("--holdout", 3)), config.camera_delay_s);
        } else if (command == "rig-log") {
            convert_rig_logs(arguments);
        } else if (command == "demo-data") {
            make_demo_data(stand_in_limits(config));
        } else if (command == "scenario") {
            return fly_scenario(stand_in_limits(config), arguments);
        } else if (command == "send") {
            return send_command(config, arguments);
        } else if (command == "receive") {
            receive_targets(config, arguments);
        } else {
            throw Error("unknown command " + command + "; see m4 help");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "m4: " << error.what() << '\n';
        return 1;
    }
}
