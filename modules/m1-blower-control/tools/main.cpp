// m1: the computer-side tools of the blower controller in one program.
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

#include "characterize.hpp"
#include "cli.hpp"

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif

static const char* const HELP = R"(m1 - tools of the blower speed controller

m1 characterize    runs the test plan and writes the dataset for M4 (R1.11)
    --port PORT        real board, e.g. COM7, /dev/ttyUSB0, /dev/cu.usbserial-0001 (default: virtual board)
    --baud N           default 115200
    --plan PLAN        blower: no ball in the tube (default)
                       ball: ball in the tube, needs --heights, adds to the blower plan's folder in --out
                       all: both (default with --heights)
    --heights N        UDP port of M2's height messages (rig)
    --out FOLDER       default reports/generated/dataset_<time>
    --gain X           virtual board: speed error of the simulated blower, e.g. 0.8
    --no-top           the rig has no top blower: leaves its tests out
    --no-plots
m1 characterize --validate FOLDER      only checks a dataset

m1 demo            the module demo: steps, link loss, limits, fault, E-stop, with a live window
    --port PORT        board with the esp32_simblower firmware (default: virtual board)
    --no-plot          console only
    --fast             virtual board: not in real time
m1 manual          play M3 by hand: type speeds and faults, see the live window
    --port PORT, --no-plot
    --save FILE.svg    saves the last 20 s when you quit

m1 report          runs the tests and writes reports/generated/report_<system>_<time>.md
    --tests FOLDER     where the test programs are (default: next to m1)
    --firmware         also builds the ESP32 firmware (needs PlatformIO)
)";

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    const std::string command = args.empty() ? "help" : args[0];
    const std::vector<std::string> rest(args.empty() ? args.end() : args.begin() + 1, args.end());
#ifdef _WIN32
    timeBeginPeriod(1);  // 1 ms sleeps, for the 10 ms command cycle
#endif
    try {
        if (command == "characterize")
            return m1::characterize_command(rest);
        if (command == "demo")
            return m1::demo_command(rest);
        if (command == "manual")
            return m1::manual_command(rest);
        if (command == "report")
            return m1::report_command(rest);
        std::printf("%s", HELP);
        return command == "help" || command == "--help" || command == "-h" ? 0 : 2;
    } catch (const m1::UsageError& e) {
        std::fprintf(stderr, "m1 %s: %s (see: m1 help)\n", command.c_str(), e.what());
        return 2;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "m1 %s: %s\n", command.c_str(), e.what());
        return 1;
    }
}
