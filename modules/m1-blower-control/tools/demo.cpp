// m1 demo: the module demo of Section 4.6. Speed steps on live plots, then the link-loss, limit, fault and E-stop
// tests, against the simulated blower. Every scene prints what should happen and what the controller reported.
#include <atomic>
#include <cstdio>
#include <exception>
#include <thread>

#include "cli.hpp"
#include "live.hpp"

namespace m1 {

namespace {

void play(M3Player& m3, LiveView& view) {
    auto scene = [&](const char* title, const char* expected) {
        view.set_title(title);
        view.mark(title);
        std::printf("\n== %s\n   expected: %s\n", title, expected);
        std::fflush(stdout);
    };
    auto report = [&] {
        const FanState& s = m3.last();
        std::printf("   reported: state %s, fault %s, %d rpm, power %.1f %%\n", state_name(s.state),
                    fault_name(s.fault), s.rpm, s.bottom_pm / 10.0);
        std::fflush(stdout);
    };

    scene("power-up", "state off; enabling commands without re-arm do nothing");
    m3.hold(3000, 0.5);
    report();
    scene("re-arm", "armed after the re-arm flag");
    m3.rearm();
    report();
    scene("speed steps 30 > 70 > 50 > 30 %", "each new speed within 500 ms, little overshoot");
    for (int rpm : {1800, 4200, 3000, 1800}) {
        m3.hold(rpm, 1.5);
        report();
    }
    scene("link loss", "M3 goes silent: outputs off within 100 ms, state off (latched)");
    m3.silent(0.5);
    report();
    scene("valid commands again", "still off until re-armed");
    m3.hold(3000, 0.5);
    report();
    m3.rearm();
    scene("limits", "absurd speed and power limit 50 %: never above 50 %");
    view.set_limit(500);
    m3.config(65.0, 65.0, 65535, 500);
    m3.hold(65535, 1.5);
    report();
    m3.config(0.3, 4.0);
    view.set_limit(POWER_MAX_PM);
    scene("speed signal cut", "fault within 300 ms, blower off, latched");
    m3.hold(3000, 1.0);
    m3.set_sim(CT_SIM_NO_SIGNAL);
    m3.hold(3000, 0.6);
    report();
    m3.set_sim(0);
    m3.hold(3000, 0.4);
    m3.rearm();
    m3.hold(3000, 1.0);
    scene("E-stop", "E-stop in fan_state within 20 ms; no restart until released and re-armed");
    m3.set_sim(CT_SIM_ESTOP);
    m3.hold(3000, 0.5);
    report();
    m3.set_sim(0);
    m3.hold(3000, 0.5);
    report();
    m3.rearm();
    m3.hold(3000, 1.0);
    report();
    scene("done", "the window stays open until you close it");
}

}  // namespace

int demo_command(const std::vector<std::string>& args) {
    const Options options(args, {"--port", "--baud"}, {"--no-plot", "--fast"});
    std::unique_ptr<Link> link = open_link(options, 1.0, !options.has("--fast"));
    LiveView view(12);
    M3Player m3(*link, [&](const Command& c, const FanState& s) { view.sample(c, s); });

    std::exception_ptr error;
    std::atomic<bool> stopped{false};
    std::thread scenes([&] {
        try {
            play(m3, view);
        } catch (...) {
            error = std::current_exception();
            stopped = true;
        }
    });
    if (!options.has("--no-plot") && !show_window(view, "M1 - blower speed control demo", stopped))
        std::printf("no window can be opened here: console only\n");
    scenes.join();
    if (error)
        std::rethrow_exception(error);
    return 0;
}

}  // namespace m1
