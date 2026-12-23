// The computer-side tools against the virtual board (the real core and the simulated blower).
//
// R1.11 / T1.11: the tool runs a test plan unattended and writes a valid dataset. The blower plan (speed curve, speed
// sweep, spin-up, steps, top levels; three repetitions), then the ball plan (hover speeds, ball steps, top assist) on
// a simulated ball that plays M2. Pass: finishes alone; every file passes the dataset checks.
// R1.13 / T1.13: M1 runs alone on Windows and Linux: the tools and the board understand each other over the real
// frames, in simulated time and over a serial port in real time.
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>

#include <unity.h>

#include "characterize.hpp"
#include "cli.hpp"
#include "dataset.hpp"
#include "fake_board.hpp"
#include "link.hpp"
#include "live.hpp"
#include "sim_ball.hpp"

namespace fs = std::filesystem;
using namespace m1;

static fs::path g_folder;  // a new empty folder for every test

void setUp(void) {
    static int count = 0;
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    g_folder = fs::temp_directory_path() / ("m1_test_" + std::to_string(now) + "_" + std::to_string(++count));
    fs::create_directories(g_folder);
}

void tearDown(void) {
    std::error_code ignored;
    fs::remove_all(g_folder, ignored);
}

namespace {

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

void quiet(const std::string&) {}

fs::path blower_dataset(double gain = 1.0) {
    const fs::path out = g_folder / "dataset";
    VirtualBoard board(gain);
    Characterizer run(board, nullptr, quiet);
    run.run_blower();
    write_dataset(out, run.data(), {{"format", json_text(FORMAT_VERSION)}, {"plans", "[\"blower\"]"}}, false);
    return out;
}

Dataset add_ball_plan(const fs::path& out, SimBall ball) {
    VirtualBoard board;
    Characterizer run(board, &ball, quiet, last_run(out) + 1);
    run.run_ball();
    write_dataset(out, run.data(), {{"format", json_text(FORMAT_VERSION)}, {"plans", "[\"ball\"]"}}, true);
    return run.data();
}

void check_valid(const fs::path& out) {
    const auto errors = validate(out);
    TEST_ASSERT_TRUE_MESSAGE(errors.empty(), errors.empty() ? "" : errors[0].c_str());
}

void check_error(const std::vector<std::string>& errors, const std::string& part) {
    for (const std::string& e : errors)
        if (e.find(part) != std::string::npos)
            return;
    TEST_FAIL_MESSAGE(("no problem reported with: " + part).c_str());
}

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

void write(const fs::path& path, const std::string& text) { std::ofstream(path, std::ios::binary) << text; }

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size())
        text.replace(at, from.size(), to);
    return text;
}

void check_throws(const std::function<void()>& action, const std::string& part) {
    try {
        action();
    } catch (const std::exception& e) {
        TEST_ASSERT_TRUE_MESSAGE(std::string(e.what()).find(part) != std::string::npos, e.what());
        return;
    }
    TEST_FAIL_MESSAGE(("no error with: " + part).c_str());
}

using Runs = std::map<int, Table>;  // rows of dataset.csv by run number
Runs runs_of(const fs::path& out) {
    Runs runs;
    Table rows = read_csv(out / CONTRACT_FILE);
    for (size_t i = 1; i < rows.size(); ++i)
        runs[std::atoi(rows[i][2].c_str())].push_back(rows[i]);
    return runs;
}

}  // namespace

// --- R1.11 ---------------------------------------------------------------------------------------

void test_R1_11a_full_plan_unattended_valid_dataset(void) {
    const auto start = std::chrono::steady_clock::now();
    const fs::path out = blower_dataset();
    const double seconds = seconds_since(start);
    check_valid(out);
    bench_metric("R1.11", "full blower plan, 3 repetitions, wall time (virtual board)", seconds, 120, "<=", "s");
    TEST_ASSERT_TRUE(seconds <= 120);
    for (const Row& r : read_csv(out / "speed_curve.csv"))
        if (r[1] == "900")
            TEST_ASSERT_DOUBLE_WITHIN(60, 6005, std::atof(r[2].c_str()));  // the model's speed at 90 % power
    add_ball_plan(out, SimBall());
    const auto errors = validate(out);
    bench_metric("R1.11", "dataset problems, both plans", static_cast<double>(errors.size()), 0, "==", "");
    check_valid(out);
    TEST_ASSERT_EQUAL(4, write_plots(out).size());
    TEST_ASSERT_TRUE(read(out / "ball_runs.svg").find("</svg>") != std::string::npos);
}

void test_R1_11b_dataset_csv_is_the_contract_format(void) {
    const fs::path out = blower_dataset();
    TEST_ASSERT_EQUAL_STRING(CONTRACT_HEADER.c_str(), read(out / CONTRACT_FILE).substr(0, CONTRACT_HEADER.size()).c_str());
    TEST_ASSERT_TRUE(validate_samples(out).empty());
    std::set<std::string> tests;
    std::set<int> speeds;
    int expected_run = 1;
    for (const auto& [run, rows] : runs_of(out)) {
        TEST_ASSERT_EQUAL(expected_run++, run);
        TEST_ASSERT_EQUAL_STRING("0", rows[0][0].c_str());  // t_ms from 0, and one test per run
        const std::string test = rows[0][1];
        tests.insert(test);
        int last = 0;
        for (const Row& r : rows) {
            TEST_ASSERT_EQUAL_STRING(test.c_str(), r[1].c_str());
            TEST_ASSERT_TRUE(std::atoi(r[0].c_str()) >= last);
            last = std::atoi(r[0].c_str());
            TEST_ASSERT_EQUAL(test == "speed_curve", r[3].empty());   // bench rows carry power, not speed
            TEST_ASSERT_EQUAL(test != "speed_curve", r[5].empty());
            TEST_ASSERT_TRUE(r[10].empty() && r[11] == "0");          // no ball, no height
            if (test == "speed_sweep")
                speeds.insert(std::atoi(r[3].c_str()));
        }
    }
    const std::set<std::string> all = {"speed_curve", "speed_sweep", "spin_up", "speed_step", "top_levels"};
    TEST_ASSERT_TRUE(tests == all);
    const auto sweep = sweep_speeds();
    TEST_ASSERT_TRUE(speeds == std::set<int>(sweep.begin(), sweep.end()));
}

// Rehearsal of the rig plan (R1.12 runs it on the real ball): hover speed found within 1 %, ball_step and top_assist
// runs present with heights, the ball stays within 150..850 mm.
static void ball_plan(double hover_rpm, double v_terminal) {
    const fs::path out = blower_dataset();
    const Dataset data = add_ball_plan(out, SimBall(hover_rpm, v_terminal));
    check_valid(out);
    const Table& found = data.summaries.at("hover.csv");
    TEST_ASSERT_EQUAL(9, found.size());
    for (const Row& r : found)
        TEST_ASSERT_DOUBLE_WITHIN(0.01 * hover_rpm, hover_rpm, std::atof(r[2].c_str()));
    std::map<std::string, int> count;
    int expected_run = 1;
    for (const auto& [run, rows] : runs_of(out)) {
        TEST_ASSERT_EQUAL(expected_run++, run);  // the ball plan continues the numbering
        const std::string test = rows[0][1];
        ++count[test];
        if (test != "ball_step" && test != "top_assist")
            continue;
        int heights = 0;
        for (const Row& r : rows) {
            if (r[11] != "1")
                continue;
            ++heights;
            const double h = std::atof(r[10].c_str());
            TEST_ASSERT_TRUE(h >= 150 && h <= 850);
        }
        TEST_ASSERT_TRUE(heights >= 10);
    }
    TEST_ASSERT_EQUAL(9, count["ball_step"]);
    TEST_ASSERT_EQUAL(9, count["top_assist"]);
}
void test_R1_11c_ball_plan_on_a_simulated_ball(void) { ball_plan(3000, 2500); }
void test_R1_11c_ball_plan_on_a_ball_that_floats_early(void) { ball_plan(2000, 1500); }
void test_R1_11c_ball_plan_on_a_ball_that_floats_late(void) { ball_plan(4500, 4000); }

void test_R1_11d_plan_also_valid_with_model_error(void) {
    check_valid(blower_dataset(0.8));
    check_valid(blower_dataset(1.2));
}

void test_R1_11e_ball_plan_needs_heights_and_the_blower_folder(void) {
    const std::string out = g_folder.string();
    check_throws([&] { characterize_command({"--plan", "ball", "--out", out}); }, "--heights");
    check_throws([&] { characterize_command({"--plan", "ball", "--heights", "5011", "--out", out}); }, "--out");
    check_throws([&] { characterize_command({"--plan", "other"}); }, "--plan");
    check_throws([&] { characterize_command({"--prot", "COM7"}); }, "unknown option");
    check_throws([&] { characterize_command({"--port"}); }, "needs a value");
}

void test_R1_11f_checks_reject_broken_datasets(void) {
    const fs::path out = blower_dataset();
    std::string kept;
    for (const Row& r : read_csv(out / "spinup.csv"))
        if (r[0] != "3")
            for (size_t i = 0; i < r.size(); ++i)
                kept += r[i] + (i + 1 < r.size() ? "," : "\n");
    write(out / "spinup.csv", kept);
    check_error(validate(out), "spinup.csv: repetitions");
    const std::string good = read(out / CONTRACT_FILE);
    write(out / CONTRACT_FILE, replaced(good, ",speed_sweep,", ",speed_swep,"));
    check_error(validate(out), "no speed_sweep run");
    write(out / CONTRACT_FILE, "time" + good.substr(4));
    check_error(validate(out), "dataset.csv: header");
    write(out / CONTRACT_FILE, good + "5,speed_curve,1,1000,0,,900,300,0,2,,0\n");
    check_error(validate(out), "t_ms goes backwards");
    write(out / CONTRACT_FILE, good + "0,extra,999,1000,0,300,900,300,0,2,,0\n");
    check_error(validate(out), "exactly one of cmd_rpm");
    write(out / CONTRACT_FILE, good + "0,extra,999,1000,4,,x,300,0,2,500.5,0\n");
    check_error(validate(out), "rpm bad value 'x'");
    check_error(validate(out), "top_level must be 0..3");
    check_error(validate(out), "height_mm and height_valid disagree");
    write(out / CONTRACT_FILE, good);
    write(out / "top_levels.csv", "rep,level,top_power\n");
    check_error(validate(out), "top_levels.csv: header");
    fs::remove(out / "meta.json");
    check_error(validate(out), "meta.json missing");
}

void test_R1_11i_plan_without_a_top_blower(void) {
    const fs::path out = g_folder / "dataset";
    const Meta blower = {{"format", json_text(FORMAT_VERSION)}, {"plans", "[\"blower\"]"}, {"top_blower", "false"}};
    const Meta ball = {{"format", json_text(FORMAT_VERSION)}, {"plans", "[\"ball\"]"}, {"top_blower", "false"}};
    VirtualBoard board, board2;
    Characterizer first(board, nullptr, quiet, 1, false);
    first.run_blower();
    write_dataset(out, first.data(), blower, false);
    SimBall simulated;
    Characterizer second(board2, &simulated, quiet, last_run(out) + 1, false);
    second.run_ball();
    write_dataset(out, second.data(), ball, true);
    check_valid(out);
    for (const auto& [run, rows] : runs_of(out)) {
        TEST_ASSERT_TRUE(rows[0][1] != "top_levels" && rows[0][1] != "top_assist");
        for (const Row& r : rows)
            TEST_ASSERT_EQUAL_STRING("0", r[8].c_str());  // the top blower is never on
    }
}

// A dataset must not go on silently after the controller has switched off.
void test_R1_11g_a_fault_during_the_plan_stops_it(void) {
    VirtualBoard board;
    int lines = 0;
    Characterizer run(board, nullptr, [&](const std::string&) {
        if (++lines == 2)
            board.set_sim(CT_SIM_NO_SIGNAL);  // the speed wire breaks at the second repetition
    });
    check_throws([&] { run.run_blower(); }, "no speed at start");
    VirtualBoard pressed;
    pressed.set_sim(CT_SIM_ESTOP);
    Characterizer blocked(pressed, nullptr, quiet);
    check_throws([&] { blocked.run_blower(); }, "does not arm (state estop)");
}

// M2's messages, from the examples of the shared contract (shared/contract/test_vectors/json_vectors.json).
void test_R1_11h_heights_from_m2_messages(void) {
    const std::string message = R"({"type":"height","src":"m2","session":11,"t":123456,"raw_mm":512.3,"raw_valid":true,)"
                                R"("filt_mm":510.9,"vel_mm_s":-12.5,"filt_valid":true,"bridged":false,"frame":1234})";
    TEST_ASSERT_TRUE(height_of_message(message).has_value());
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 510.9, *height_of_message(message));
    TEST_ASSERT_FALSE(height_of_message(replaced(message, "\"filt_valid\":true", "\"filt_valid\":false")));
    TEST_ASSERT_FALSE(height_of_message(replaced(message, "510.9", "null")));
    TEST_ASSERT_FALSE(height_of_message(replaced(message, "\"type\":\"height\"", "\"type\":\"status\"")));
    TEST_ASSERT_FALSE(height_of_message(message.substr(0, 150)));
    TEST_ASSERT_FALSE(height_of_message(""));
    const Meta nested = json_members(R"( { "a" : [1, {"b": "}"}], "c\"d": "x,y" } )");
    TEST_ASSERT_EQUAL(2, nested.size());
    TEST_ASSERT_EQUAL_STRING(R"([1, {"b": "}"}])", member(nested, "a").c_str());
}

// --- R1.13 ---------------------------------------------------------------------------------------

void test_R1_13a_tool_and_board_over_the_frames(void) {
    VirtualBoard board;
    M3Player m3(board);
    m3.hold(0, 0.05);
    TEST_ASSERT_EQUAL(M1_OFF, m3.last().state);
    TEST_ASSERT_EQUAL(M1F_POWER_UP, m3.last().fault);
    TEST_ASSERT_TRUE(m3.rearm());
    m3.hold(3000, 1.5, 2);
    TEST_ASSERT_EQUAL(M1_RUN, m3.last().state);
    TEST_ASSERT_INT_WITHIN(60, 3000, m3.last().rpm);
    TEST_ASSERT_EQUAL(700, m3.last().top_pm);
    TEST_ASSERT_EQUAL(m3.seq(), m3.last().echo_seq);
    int ms = 0;  // link loss, seen from the tool in 1 ms steps
    while (board.outputs_on() && ms < 300) {
        board.cycle({}, 1);
        ++ms;
    }
    bench_metric("R1.13", "link loss over the frames (tool <-> virtual board): outputs off after", ms, 100, "<=", "ms");
    TEST_ASSERT_TRUE(ms <= 100);
    TEST_ASSERT_TRUE(m3.rearm());
    m3.hold(3000, 1.0);
    m3.set_sim(CT_SIM_ESTOP);
    m3.hold(3000, 0.02);
    TEST_ASSERT_EQUAL(M1_ESTOP, m3.last().state);
    m3.set_sim(0);
    m3.hold(3000, 0.3);
    TEST_ASSERT_EQUAL(M1_OFF, m3.last().state);
    TEST_ASSERT_TRUE(m3.rearm());
    m3.hold(3000, 1.0);
    m3.set_sim(CT_SIM_NO_SIGNAL);
    m3.hold(3000, 0.5);
    TEST_ASSERT_EQUAL(M1_FAULT, m3.last().state);
    TEST_ASSERT_EQUAL(M1F_SPEED_LOST, m3.last().fault);
}

void test_R1_13b_settings_reach_the_board(void) {
    VirtualBoard board;
    M3Player m3(board);
    TEST_ASSERT_TRUE(m3.rearm());
    m3.config(65.0, 65.0, 65535, 500);  // absurd gains, power limit 50 %
    int most = 0;
    for (const FanState& s : m3.hold(65535, 1.5))
        most = std::max(most, s.bottom_pm);
    TEST_ASSERT_TRUE(most > 400 && most <= 500);
}

void test_R1_13c_serial_link_in_real_time(void) {
#ifdef _WIN32
    TEST_IGNORE_MESSAGE("Windows has no pseudo serial ports");
#else
    FakeBoard fake(400);  // answers only after 0.4 s, like a board that has just been reset
    SerialBoard board(fake.port());
    int samples = 0;
    M3Player m3(board, [&](const Command&, const FanState&) { ++samples; });
    TEST_ASSERT_TRUE(m3.rearm());
    samples = 0;
    const auto start = std::chrono::steady_clock::now();
    m3.hold(3000, 1.5, 1);
    TEST_ASSERT_DOUBLE_WITHIN(0.4, 1.5, seconds_since(start));  // 10 ms cycles in real time
    TEST_ASSERT_INT_WITHIN(40, 150, samples);
    TEST_ASSERT_EQUAL(M1_RUN, m3.last().state);
    TEST_ASSERT_INT_WITHIN(100, 3000, m3.last().rpm);
    m3.set_sim(CT_SIM_ESTOP);  // goes to the board as a sim_ctrl frame
    m3.hold(3000, 0.1);
    TEST_ASSERT_EQUAL(M1_ESTOP, m3.last().state);
    m3.set_sim(0);
    m3.hold(3000, 0.1);
    TEST_ASSERT_TRUE(m3.rearm());
    m3.silent(0.3);
    TEST_ASSERT_EQUAL(M1_OFF, m3.last().state);
    TEST_ASSERT_EQUAL(M1F_LINK_LOST, m3.last().fault);
    fake.unplug();
    check_throws([&] { m3.hold(0, 3.0); }, "stopped answering");
#endif
}

void test_R1_13d_wrong_ports_are_reported(void) {
    check_throws([] { SerialBoard board("no_such_port"); }, "cannot open");
#ifndef _WIN32
    FakeBoard silent(2000);
    check_throws([&] { SerialBoard board(silent.port(), 115200, 0.3); }, "no fan_state");
#endif
}

// The picture of the demo programs: the last seconds only, the wanted speed only while the blower may run.
void test_R1_13e_live_view_keeps_the_last_seconds(void) {
    VirtualBoard board;
    LiveView view(2.0);
    M3Player m3(board, [&](const Command& c, const FanState& s) { view.sample(c, s); });
    m3.hold(3000, 0.5);  // not armed
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0, view.panels()[0].curves[0].y.back());
    TEST_ASSERT_TRUE(view.title().find("off (power-up)") != std::string::npos);
    m3.rearm();
    m3.hold(3000, 1.0);
    view.mark("speed 3000");
    m3.config(0.3, 4.0);  // the speed command stays
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 3000, view.panels()[0].curves[0].y.back());
    TEST_ASSERT_EQUAL(1, view.panels()[0].marks.size());
    m3.hold(3000, 3.0);
    const auto panels = view.panels();
    TEST_ASSERT_DOUBLE_WITHIN(0.03, 2.0, panels[0].curves[0].x.back() - panels[0].curves[0].x.front());
    TEST_ASSERT_TRUE(panels[0].marks.empty());
    write_svg(g_folder / "view.svg", view.title(), panels, 1200, 660);
    TEST_ASSERT_TRUE(fs::file_size(g_folder / "view.svg") > 1000);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_R1_11a_full_plan_unattended_valid_dataset);
    RUN_TEST(test_R1_11b_dataset_csv_is_the_contract_format);
    RUN_TEST(test_R1_11c_ball_plan_on_a_simulated_ball);
    RUN_TEST(test_R1_11c_ball_plan_on_a_ball_that_floats_early);
    RUN_TEST(test_R1_11c_ball_plan_on_a_ball_that_floats_late);
    RUN_TEST(test_R1_11d_plan_also_valid_with_model_error);
    RUN_TEST(test_R1_11e_ball_plan_needs_heights_and_the_blower_folder);
    RUN_TEST(test_R1_11f_checks_reject_broken_datasets);
    RUN_TEST(test_R1_11g_a_fault_during_the_plan_stops_it);
    RUN_TEST(test_R1_11h_heights_from_m2_messages);
    RUN_TEST(test_R1_11i_plan_without_a_top_blower);
    RUN_TEST(test_R1_13a_tool_and_board_over_the_frames);
    RUN_TEST(test_R1_13b_settings_reach_the_board);
    RUN_TEST(test_R1_13c_serial_link_in_real_time);
    RUN_TEST(test_R1_13d_wrong_ports_are_reported);
    RUN_TEST(test_R1_13e_live_view_keeps_the_last_seconds);
    return UNITY_END();
}
