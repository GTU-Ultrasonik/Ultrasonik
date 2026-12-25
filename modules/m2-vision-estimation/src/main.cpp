// The `m2` program.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <opencv2/imgcodecs.hpp>

#include "tools.hpp"
#include "view.hpp"

namespace m2 {

volatile std::sig_atomic_t interrupted = 0;

namespace {

const char* const HELP =
    "m2 run [options]              the vision program\n"
    "    --source camera           the camera (default)\n"
    "    --source synth:SCENARIO   synthetic video, no camera needed (m2 synth lists the "
    "scenarios)\n"
    "    --source video:FILE       a video file\n"
    "    --view                    window with the camera's picture and the heights\n"
    "    --hand                    hand mode on from the start (key h in the window)\n"
    "    --status                  one line per second\n"
    "    --duration S  --loop      length of a synthetic video (60); repeat it\n"
    "    --fast                    a video as fast as possible, not in real time\n"
    "    --serial PORT             serial port to M3 (else from the settings)\n"
    "    --udp HOST:PORT           where the heights go (repeatable; else from the settings)\n"
    "    --no-command              do not listen for commands\n"
    "    --recalibrate             ignore the saved calibration\n"
    "    --config FILE             settings (default config/m2_config.json, else the example)\n"
    "    --snapshot FILE           save the window as a picture at the end\n"
    "m2 supervise [run options]    runs `m2 run` and starts it again within 2 s if it ever stops\n"
    "m2 calibrate                  calibrates the camera from the marks and saves it\n"
    "m2 bench fps [--seconds S]    T2.1: 60 fps on average, no second below 55 (300 s)\n"
    "m2 bench delay --port PORT    T2.1: camera delay, with an LED on a spare ESP32 "
    "(firmware/led_delay)\n"
    "m2 bench ball [--seconds S]   is the ball seen? needs no marks (30 s)\n"
    "m2 bench rod                  T2.3: ball on the calibration rod\n"
    "m2 bench hand                 height of a hand beside the tube\n"
    "m2 synth [SCENARIO] [--out F] lists the scenarios, or writes a video F.avi and its truth "
    "F.csv\n"
    "m2 receive udp PORT           plays M5 (5010) or M4 (5006): prints what arrives\n"
    "m2 receive serial PORT        plays M3: prints the heights\n"
    "m2 send PARAM VALUE           plays M5: threshold, filter_strength, hand_follow (0 or 1)\n"
    "m2 send recalibrate\n";

class Arguments {
public:
    explicit Arguments(std::vector<std::string> words) : words_(std::move(words)) {}
    bool flag(const std::string& name) {
        const auto it = std::find(words_.begin(), words_.end(), name);
        if (it == words_.end())
            return false;
        words_.erase(it);
        return true;
    }
    std::optional<std::string> value(const std::string& name) {
        const auto it = std::find(words_.begin(), words_.end(), name);
        if (it == words_.end())
            return std::nullopt;
        if (it + 1 == words_.end())
            throw Error(name + " needs a value");
        const std::string v = *(it + 1);
        words_.erase(it, it + 2);
        return v;
    }
    double number(const std::string& name, double fallback) {
        const auto text = value(name);
        return text ? std::atof(text->c_str()) : fallback;
    }
    std::string word() {  // the next one that is left
        if (words_.empty())
            return "";
        const std::string w = words_.front();
        words_.erase(words_.begin());
        return w;
    }
    void done() const {
        if (!words_.empty())
            throw Error("unknown argument '" + words_.front() + "'; `m2 help` lists them");
    }

private:
    std::vector<std::string> words_;
};

int run(Arguments args) {
    const Config config = Config::load(args.value("--config").value_or(""));
    const std::string source_name = args.value("--source").value_or("camera");
    const double duration = args.number("--duration", 60);
    const bool realtime = !args.flag("--fast"), loop = args.flag("--loop");
    const bool window = args.flag("--view"), status = args.flag("--status"),
               hand = args.flag("--hand");
    const bool no_command = args.flag("--no-command"), recalibrate = args.flag("--recalibrate");
    const std::optional<std::string> snapshot = args.value("--snapshot");
    Outputs out;
    const std::string port = args.value("--serial").value_or(config.outputs.serial_port);
    out.udp = config.outputs.udp_targets;
    for (bool first = true; const auto target = args.value("--udp"); first = false) {
        const size_t colon = target->rfind(':');
        if (colon == std::string::npos)
            throw Error("--udp needs HOST:PORT");
        if (first)
            out.udp.clear();
        out.udp.emplace_back(target->substr(0, colon), std::atoi(target->c_str() + colon + 1));
    }
    args.done();

    const size_t colon = source_name.find(':');
    const std::string kind = source_name.substr(0, colon);
    const std::string what = colon == std::string::npos ? "" : source_name.substr(colon + 1);
    const bool live = kind == "camera";
    std::unique_ptr<Source> source;
    if (live) {
        auto camera = std::make_unique<CameraSource>(config);
        std::printf("%s", camera->summary().c_str());
        source = std::move(camera);
    } else if (kind == "synth") {
        auto synthetic =
            std::make_unique<SyntheticSource>(scenario_from(what, duration), realtime, loop);
        out.ball_target = synthetic->ball_target();
        source = std::move(synthetic);
    } else if (kind == "video") {
        source = std::make_unique<VideoSource>(module_path(what), realtime, loop);
    } else {
        throw Error("unknown source '" + source_name + "': camera, synth:SCENARIO or video:FILE");
    }

    // A video is calibrated from its own marks, and that calibration is never saved.
    VisionCore core(
        config, live && !recalibrate ? Calibration::load(config.calibration_file) : std::nullopt,
        live);
    core.set_hand_mode(hand);
    if (!port.empty())
        out.serial = std::make_unique<SerialPort>(port, config.outputs.serial_baud);
    out.command_port = no_command ? -1 : config.outputs.command_port;
    out.hand_targets = true;
    View view(config);
    VisionApp app(config, *source, core, std::move(out),
                  [&](const HeightMsg& msg, const Measurement& m, const Frame& f) {
                      if (window || snapshot)
                          view.push(msg, m, f);
                  });
    std::printf("m2: session %08x, source %s, serial %s, commands on %d\n", app.session(),
                source_name.c_str(), port.empty() ? "-" : port.c_str(), app.command_port());
    std::fflush(stdout);

    auto done = [&] {
        return interrupted || app.finished();
    };
    if (window) {
        view.run(core, done);
    } else {
        for (double next = now_s() + 1; !done(); sleep_until(now_s() + 0.05)) {
            if (!status || now_s() < next)
                continue;
            next += 1;
            int invalid = 0;
            for (const auto& [reason, count] : core.invalid_reasons())
                invalid += count;
            std::printf("frames %d  fps %.1f  skipped %u  calibration %s  invalid %d%s\n",
                        app.frames(), app.last_fps(), app.skipped(),
                        core.calibrated() ? "ok" : ("NOT OK: " + core.calibration_result()).c_str(),
                        invalid, core.hand_mode() ? "  hand mode" : "");
            std::fflush(stdout);
        }
    }
    app.stop();
    if (snapshot)
        cv::imwrite(*snapshot, view.draw(core));
    return 0;
}

int supervise(const std::string& program, std::vector<std::string> options) {
    options.erase(std::remove(options.begin(), options.end(), "--"), options.end());
    std::vector<std::string> command = {program, "run"};
    command.insert(command.end(), options.begin(), options.end());
    for (int restarts = 0; !interrupted; ++restarts) {
        Child child(command);
        std::printf("supervisor: child pid %ld (restarts %d)\n", child.id(), restarts);
        std::fflush(stdout);
        while (!interrupted && child.running())
            sleep_until(now_s() + 0.05);
        if (!interrupted) {
            std::printf("supervisor: the program stopped; starting it again\n");
            sleep_until(now_s() + 0.2);
        }
    }
    return 0;
}

int calibrate(Arguments args) {
    const Config config = Config::load(args.value("--config").value_or(""));
    args.done();
    CameraSource camera(config);
    std::printf("%s", camera.summary().c_str());
    const std::optional<Frame> f = camera.read();
    if (!f)
        throw Error("the camera sends no pictures");
    const auto marks =
        find_marks(f->image, config.geometry.mark_band, config.detection.mark_threshold);
    std::printf("marks found at columns:");
    for (double m : marks)
        std::printf(" %.1f", m);
    std::printf("\n");
    const Calibration c = Calibration::fit(marks, config);
    c.save(config.calibration_file);
    std::printf("calibrated, residual %.2f mm; saved %s\n", c.residual_mm,
                config.calibration_file.string().c_str());
    return 0;
}

int synth(Arguments args) {
    const std::string out = args.value("--out").value_or("");
    const double duration = args.number("--duration", 10);
    const std::string spec = args.word();
    args.done();
    if (spec.empty()) {
        std::printf("%s", SCENARIO_HELP);
        return 0;
    }
    if (out.empty())
        throw Error("where to? add --out FILE (without an ending)");
    Synth video(scenario_from(spec, duration));
    const SynthCamera& cam = video.scenario().camera;
    if (const fs::path folder = fs::path(out).parent_path(); !folder.empty())
        fs::create_directories(folder);
    cv::VideoWriter writer(out + ".avi", cv::VideoWriter::fourcc('M', 'J', 'P', 'G'),
                           video.scenario().fps, {cam.width, cam.height});
    if (!writer.isOpened())
        throw Error("cannot write " + out + ".avi");
    std::string table = "frame,t_s,truth_mm,seen_mm,has_ball,hand_mm\n";
    for (int i = 0; i < video.frames(); ++i) {
        const SynthFrame f = video.next();
        writer.write(f.image);
        table +=
            format("%d,%.6f,%.3f,%.3f,%d,", f.frame_no, f.t_s, f.truth_mm, f.seen_mm, f.has_ball) +
            (std::isfinite(f.hand_mm) ? format("%.3f\n", f.hand_mm) : "\n");
    }
    write_file(out + ".csv", table);
    std::printf("wrote %s.avi and %s.csv\n", out.c_str(), out.c_str());
    return 0;
}

int bench(Arguments args) {
    const Config config = Config::load(args.value("--config").value_or(""));
    const double seconds = args.number("--seconds", 0);
    const std::string port = args.value("--port").value_or("");
    const int repetitions = static_cast<int>(args.number("--repetitions", 20));
    const std::string test = args.word();
    args.done();
    if (test == "delay") {
        if (port.empty())
            throw Error("which port? for example: m2 bench delay --port /dev/ttyUSB0");
        return bench_delay(config, port, repetitions);
    }
    if (test == "fps")
        return bench_fps(config, seconds > 0 ? seconds : 300);
    if (test == "ball")
        return bench_ball(config, seconds > 0 ? seconds : 30);
    if (test == "rod")
        return bench_rod(config);
    if (test == "hand")
        return bench_hand(config, seconds);
    throw Error("m2 bench ball, fps, delay, rod or hand");
}

int receive(Arguments args) {
    const double seconds = args.number("--seconds", 0);
    const std::string kind = args.word(), port = args.word();
    args.done();
    if (kind == "udp" && !port.empty())
        return receive_udp(std::atoi(port.c_str()), seconds);
    if (kind == "serial" && !port.empty())
        return receive_serial(port, 115200, seconds);
    throw Error("m2 receive udp PORT or m2 receive serial PORT");
}

int send(Arguments args) {
    const int port = static_cast<int>(args.number("--port", 5003));
    const std::string param = args.word(), value = args.word();
    args.done();
    if (param.empty() || (value.empty() && param != "recalibrate"))
        throw Error("m2 send PARAM VALUE or m2 send recalibrate");
    return send_command(param, std::atof(value.c_str()), port);
}

}  // namespace
}  // namespace m2

int main(int argc, char** argv) {
    using namespace m2;
    std::signal(SIGINT, [](int) { interrupted = 1; });
    std::signal(SIGTERM, [](int) { interrupted = 1; });
    const std::string command = argc > 1 ? argv[1] : "help";
    const std::vector<std::string> rest(argv + std::min(argc, 2), argv + argc);
    const Arguments args(rest);
    try {
        if (command == "run")
            return run(args);
        if (command == "supervise")
            return supervise(argv[0], rest);
        if (command == "calibrate")
            return calibrate(args);
        if (command == "synth")
            return synth(args);
        if (command == "bench")
            return bench(args);
        if (command == "receive")
            return receive(args);
        if (command == "send")
            return send(args);
        std::printf("%s", HELP);
        return command == "help" || command == "--help" ? 0 : 2;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "m2: %s\n", error.what());
        return 1;
    }
}
