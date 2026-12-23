// m1 manual: play M3 by hand and change speed, top level, limits and gains live.
//
// Commands are sent every 10 ms in the background, like M3 does, so the board keeps running while you type. The
// window shows commanded and measured speed, power and every command you typed.
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>

#include "cli.hpp"
#include "live.hpp"

namespace m1 {

namespace {

const char* const HELP = R"(
  speed <rpm>       bottom blower speed, 0..6000          e.g. speed 4200
  top <0..3>        top blower level (0 = off)            e.g. top 2
  limit <%>         power limit, 0..90 %                  e.g. limit 50
  kp <x> / ki <x>   PI gains (default kp 0.3, ki 4.0)     e.g. kp 0.1
  rearm             unlock after a stop (link loss, fault, E-stop, power-up)
  cut / connect     M3 goes silent / talks again (link loss test)
  estop / release   press / release the E-stop            (simulated blower only)
  fault / fix       cut / restore the speed signal        (simulated blower only)
  status            print the state now (also: Enter)
  watch [s]         print the state 4 times a second for s seconds (default 3)
  quit
)";

volatile std::sig_atomic_t g_interrupted = 0;

void pause(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// Sends what the operator asked for, every 10 ms, in its own thread.
class Sender {
public:
    explicit Sender(M3Player& m3) : m3_(m3), thread_([this] { run(); }) {}
    ~Sender() {
        stop_ = true;
        thread_.join();
    }

    struct Wish {
        int rpm = 0, top = 0, limit_pm = POWER_MAX_PM;
        double kp = 0.3, ki = 4.0;
        uint8_t sim = 0;
        bool silent = false;
        bool rearm = false, config = false, sim_changed = false;  // to do once
    };
    template <class Change>
    void change(Change change) {
        std::lock_guard<std::mutex> lock(mutex_);
        change(wish_);
    }
    bool failed() const { return failed_; }
    std::string error() const { return error_; }  // only after failed()

private:
    void run() {
        try {
            while (!stop_) {
                Wish w;
                change([&](Wish& wish) {
                    w = wish;
                    wish.rearm = wish.config = wish.sim_changed = false;
                });
                if (w.sim_changed)
                    m3_.set_sim(w.sim);
                if (w.rearm)
                    m3_.rearm();
                if (w.config)
                    m3_.config(w.kp, w.ki, 20000, w.limit_pm);
                if (w.silent)
                    m3_.silent(0.01);
                else
                    m3_.send(w.rpm, w.top);
            }
        } catch (const std::exception& e) {
            error_ = e.what();
            failed_ = true;
        }
    }

    M3Player& m3_;
    std::mutex mutex_;
    Wish wish_;
    std::string error_;
    std::atomic<bool> stop_{false}, failed_{false};
    std::thread thread_;
};

void print_status(const LiveView& view) {
    const FanState s = view.last();
    std::printf("   state %-6s fault %-18s %5d rpm   bottom %5.1f %%   top %5.1f %%\n", state_name(s.state),
                fault_name(s.fault), s.rpm, s.bottom_pm / 10.0, s.top_pm / 10.0);
}

// One line of the operator. Returns false for `quit`.
bool handle(const std::string& line, Sender& sender, LiveView& view) {
    std::istringstream in(line);
    std::string command, word;
    in >> command >> word;
    std::transform(command.begin(), command.end(), command.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::optional<double> value;
    if (!word.empty()) {
        char* end = nullptr;
        const double v = std::strtod(word.c_str(), &end);
        if (!*end && std::isfinite(v))
            value = std::clamp(v, 0.0, 1e6);
    }
    using Wish = Sender::Wish;

    if (command.empty() || command == "status") {
        print_status(view);
        return true;
    }
    if (command == "quit" || command == "exit" || command == "q")
        return false;
    if (command == "help") {
        std::printf("%s\n", HELP);
        return true;
    }
    if (command == "watch") {
        for (int i = static_cast<int>(value.value_or(3.0) * 4); i > 0 && !sender.failed(); --i) {
            print_status(view);
            std::fflush(stdout);
            pause(250);
        }
        return true;
    }
    const bool setting = command == "speed" || command == "top" || command == "limit" || command == "kp" ||
                         command == "ki";
    if (setting && !value) {
        std::printf("   needs a number, e.g. 'speed 3000'\n");
        return true;
    }
    if (command == "speed") {
        sender.change([&](Wish& w) { w.rpm = static_cast<int>(std::min<double>(*value, RPM_MAX)); });
    } else if (command == "top") {
        sender.change([&](Wish& w) { w.top = static_cast<int>(std::min(*value, 3.0)); });
    } else if (command == "limit") {
        const int pm = static_cast<int>(std::min<double>(*value * 10, POWER_MAX_PM));
        sender.change([&](Wish& w) { w.limit_pm = pm, w.config = true; });
        view.set_limit(pm);
    } else if (command == "kp") {
        sender.change([&](Wish& w) { w.kp = *value, w.config = true; });
    } else if (command == "ki") {
        sender.change([&](Wish& w) { w.ki = *value, w.config = true; });
    } else if (command == "rearm") {
        sender.change([](Wish& w) { w.rearm = true; });
    } else if (command == "cut" || command == "connect") {
        sender.change([&](Wish& w) { w.silent = command == "cut"; });
    } else if (command == "estop" || command == "release" || command == "fault" || command == "fix") {
        const unsigned bit = command == "estop" || command == "release" ? CT_SIM_ESTOP : CT_SIM_NO_SIGNAL;
        const bool on = command == "estop" || command == "fault";
        sender.change([&](Wish& w) {
            w.sim = static_cast<uint8_t>(on ? w.sim | bit : w.sim & ~bit);
            w.sim_changed = true;
        });
    } else {
        std::printf("   unknown command, type 'help'\n");
        return true;
    }
    view.mark(line);
    pause(600);
    print_status(view);
    return true;
}

}  // namespace

int manual_command(const std::vector<std::string>& args) {
    const Options options(args, {"--port", "--baud", "--save"}, {"--no-plot"});
    // Static: when the program is stopped with Ctrl+C, the console thread is still waiting for a line and must not
    // lose what it uses.
    static LiveView view(20);
    static std::atomic<bool> done{false};
    std::unique_ptr<Link> link = open_link(options, 1.0, true);
    M3Player m3(*link, [](const Command& c, const FanState& s) { view.sample(c, s); });
    static std::unique_ptr<Sender> sender;
    sender = std::make_unique<Sender>(m3);

    std::printf("M1 manual demo. The board starts locked: type 'rearm', then 'speed 3000'. 'help' lists commands.\n");
    std::signal(SIGINT, [](int) { g_interrupted = 1; });
    std::thread console([] {
        std::string line;
        while (!done) {
            std::printf("m1> ");
            std::fflush(stdout);
            if (!std::getline(std::cin, line) || done || sender->failed() || !handle(line, *sender, view))
                break;
        }
        done = true;
    });
    std::atomic<bool> over{false};  // any reason to stop
    std::thread watcher([&] {
        while (!done && !g_interrupted && !sender->failed())
            pause(20);
        over = true;
    });
    if (!options.has("--no-plot") && !show_window(view, "M1 - manual demo (live)", over))
        std::printf("no window can be opened here: console only\n");
    watcher.join();

    int code = 0;
    if (sender->failed()) {
        std::printf("\nlink stopped: %s\n", sender->error().c_str());
        code = 1;
    }
    if (options.has("--save")) {
        write_svg(options.get("--save"), view.title(), view.panels(), 1200, 660);
        std::printf("\nplot saved: %s\n", options.get("--save").c_str());
    }
    std::fflush(stdout);
    if (!done)  // the console still waits for a line, and nothing can wake it: end here. M1 switches itself off
        std::_Exit(code);  // 98 ms after the last command.
    console.join();
    sender.reset();
    return code;
}

}  // namespace m1
