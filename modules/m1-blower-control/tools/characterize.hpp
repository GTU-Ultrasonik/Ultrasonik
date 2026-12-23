// Characterization (Section 4.3, R1.11): plays M3, runs test plans unattended, repeats every test three times and
// records the dataset M4 and M3 use.
//
//   blower plan  (no ball in the tube) speed curve in bench mode (direct power), a speed sweep, spin-up at
//                30/60/100 %, speed steps, top-blower levels
//   ball plan    (rig: ball in the tube, M2's heights) hover speeds at three heights, small speed steps around the
//                hover speed (ball_step) and the top-blower assist (top_assist)
//
// Every fan_state of every run is one row of dataset.csv. One run is one uninterrupted measurement, t_ms counts
// from its start. The test names are the ones M4's model fit uses (speed_sweep, speed_step, ball_step, top_assist)
// plus M1's own (speed_curve, spin_up, top_levels, hover).
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dataset.hpp"
#include "link.hpp"

namespace m1 {

using Height = std::optional<double>;  // mm, one decimal; empty: no valid height

// Where the ball's height comes from.
class HeightSource {
public:
    virtual ~HeightSource() = default;
    // The height that belongs to a fan_state that just arrived.
    virtual Height now(const FanState& state) = 0;
};

// M2's `height` messages (JSON over UDP). Heights older than 200 ms do not count.
class UdpHeights : public HeightSource {
public:
    explicit UdpHeights(int port);  // throws std::runtime_error
    ~UdpHeights() override;
    Height now(const FanState&) override;

private:
    struct State;
    std::unique_ptr<State> state_;
};

// The filtered height in one of M2's messages; empty when it is another message or the height is not valid.
Height height_of_message(const std::string& json);

constexpr int HOVER_MM[] = {250, 500, 750};
constexpr double BALL_CENTRE_MM = 500;
constexpr double BALL_STEP_SIZES[] = {0.02, 0.04, 0.06};  // +-2/4/6 % of the hover speed, as in M4's model fit
std::vector<int> sweep_speeds();                          // speed_sweep: 8 speeds over the whole range

class Characterizer {
public:
    using Log = std::function<void(const std::string&)>;

    // heights: only for the ball plan. first_run: number of the first run in dataset.csv.
    // top_blower false: the rig has none, its tests are left out (they would show no effect, and M4's fit cannot
    // find the coefficients of a blower that does nothing).
    Characterizer(Link& link, HeightSource* heights, Log log, int first_run = 1, bool top_blower = true);

    // Both throw std::runtime_error when the controller switches off during a test (fault, E-stop, lost link).
    void run_blower();
    void run_ball();

    const Dataset& data() const { return data_; }

private:
    struct Sample {
        int t_ms, rpm;
        int top_pm;
        Height height;
    };
    using Until = std::function<bool(double height)>;

    void ensure_armed();
    void stop(double seconds = 1.5);
    void new_run(const std::string& test);
    void record(int rep, const std::string& name, int command, int top, bool bench, const FanState& s);
    std::vector<Sample> trace(int rep, const std::string& name, int command, double seconds, int top = 0,
                              bool bench = false, const Until& until = {});
    void add(const char* file, Row row) { data_.summaries[file].push_back(std::move(row)); }

    void speed_curve(int rep);
    void speed_sweep(int rep);
    void spin_up(int rep);
    void speed_steps(int rep);
    void top_levels(int rep);

    std::optional<double> hold_height(int rep, double target, double start_rpm, bool recorded);
    std::optional<double> hover(int rep);
    void ball_step(int rep, double hover_rpm);
    void top_assist(int rep, double hover_rpm);

    M3Player m3_;
    HeightSource* heights_;
    Log log_;
    bool top_blower_;
    Dataset data_;
    bool with_ball_ = false;  // heights are recorded only while the ball plan runs
    Height height_;
    int run_;
    std::string test_;
    std::optional<int> run_start_ms_;
};

int characterize_command(const std::vector<std::string>& args);

}  // namespace m1
