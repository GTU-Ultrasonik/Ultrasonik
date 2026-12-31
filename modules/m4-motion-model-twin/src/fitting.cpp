#include "fitting.hpp"

#include "ghost.hpp"
#include "uc_files.h"

#include <charconv>
#include <functional>
#include <limits>
#include <numeric>
#include <string_view>

namespace m4 {
namespace {

const double NaN = std::numeric_limits<double>::quiet_NaN();
// The columns the fit needs of the contract's dataset (UC_DATASET_COLUMNS).
enum Column { TIME, TEST, RUN, WANTED, RPM, TOP_POWER, HEIGHT, VALID, COLUMN_COUNT };
const char* const COLUMNS[] = {"t_ms", "test",         "run",       "cmd_rpm",
                               "rpm",  "top_power_pm", "height_mm", "height_valid"};

double median(std::vector<double> x) {
    size_t half = x.size() / 2;
    std::nth_element(x.begin(), x.begin() + half, x.end());
    if (x.size() % 2)
        return x[half];
    return (x[half] + *std::max_element(x.begin(), x.begin() + half)) / 2;
}

// The cells of a line, as views into it.
std::vector<std::string_view> split_commas(std::string_view line) {
    std::vector<std::string_view> cells;
    while (true) {
        const size_t comma = line.find(',');
        cells.push_back(line.substr(0, comma));
        if (comma == std::string_view::npos)
            return cells;
        line.remove_prefix(comma + 1);
    }
}

// Reads the next line without its line end; false at the end of the text.
bool next_line(std::string_view& text, std::string_view& line) {
    if (text.empty())
        return false;
    const size_t end = text.find('\n');
    line = text.substr(0, end);
    text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
    if (!line.empty() && line.back() == '\r')
        line.remove_suffix(1);
    return true;
}

}  // namespace

// --- Dataset -------------------------------------------------------------------------------------

bool Run::has_ball() const {
    return std::count_if(height.begin(), height.end(), [](double h) { return std::isfinite(h); }) >=
           10;
}

std::vector<Run> read_dataset(const fs::path& path) {
    const std::string text = read_file(path);
    std::string_view rest = text, line;
    next_line(rest, line);
    const auto header = split_commas(line);
    size_t place[COLUMN_COUNT];
    for (int i = 0; i < COLUMN_COUNT; ++i) {
        place[i] = std::find(header.begin(), header.end(), COLUMNS[i]) - header.begin();
        if (place[i] == header.size())
            throw Error(path.u8string() + " is missing the column " + COLUMNS[i]);
    }
    std::map<std::pair<int, std::string>, Run> runs;
    for (int number = 2; next_line(rest, line); ++number) {
        if (line.empty())
            continue;
        auto cells = split_commas(line);
        if (cells.size() != header.size()) {
            throw Error(
                format("%s, line %d: wrong number of columns", path.u8string().c_str(), number));
        }
        double x[COLUMN_COUNT] = {};
        for (int i = 0; i < COLUMN_COUNT; ++i) {
            const std::string_view cell = cells[place[i]];
            if (i == TEST)
                continue;
            if (cell.empty() && (i == HEIGHT || i == WANTED)) {
                x[i] = NaN;
                continue;
            }
            const char* end = cell.data() + cell.size();
            if (cell.empty() || std::from_chars(cell.data(), end, x[i]).ptr != end) {
                throw Error(format("%s, line %d: '%s' is not a number", path.u8string().c_str(),
                                   number, std::string(cell).c_str()));
            }
        }
        if (std::isnan(x[WANTED]))
            continue;  // M1 set the power itself: there is no wanted speed to fit to
        Run& run = runs[{static_cast<int>(x[RUN]), std::string(cells[place[TEST]])}];
        if (run.time.empty()) {
            run.number = static_cast<int>(x[RUN]);
            run.test = cells[place[TEST]];
        }
        run.time.push_back(x[TIME] / 1000);
        run.wanted_rpm.push_back(x[WANTED]);
        run.bottom_rpm.push_back(x[RPM]);
        run.top_power.push_back(x[TOP_POWER]);
        run.height.push_back(x[VALID] != 0 ? x[HEIGHT] : NaN);
    }
    std::vector<Run> out;
    for (auto& [number, run] : runs)
        if (run.time.size() >= 2)
            out.push_back(std::move(run));
    if (out.empty())
        throw Error(path.u8string() + " holds no runs");
    return out;
}

void write_dataset(const fs::path& path, const std::vector<Run>& runs) {
    const auto& duty = Model{}.assist_duty;
    std::string text = UC_DATASET_COLUMNS "\n";
    for (const Run& run : runs) {
        for (size_t i = 0; i < run.time.size(); ++i) {
            const bool ball = std::isfinite(run.height[i]);
            const int level = static_cast<int>(
                std::lower_bound(duty.begin(), duty.end() - 1, rounded(run.top_power[i])) -
                duty.begin());
            text += format("%lld,%s,%d,%lld,%d,,%lld,0,%lld,2,", rounded(run.time[i] * 1000),
                           run.test.c_str(), run.number, rounded(run.wanted_rpm[i]), level,
                           rounded(run.bottom_rpm[i]), rounded(run.top_power[i]));
            text += ball ? format("%.1f,1\n", run.height[i]) : ",0\n";
        }
    }
    write_file(path, text);
}

Run undo_delay(Run run, double delay_s) {
    if (delay_s <= 0 || !run.has_ball())
        return run;
    std::vector<size_t> valid;
    for (size_t i = 0; i < run.time.size(); ++i)
        if (std::isfinite(run.height[i]))
            valid.push_back(i);
    std::vector<double> moved(run.time.size(), NaN);
    size_t k = 0;  // the wanted time lies between the valid samples k and k + 1
    for (size_t i = 0; i < run.time.size(); ++i) {
        double t = run.time[i] + delay_s;
        while (k + 2 < valid.size() && run.time[valid[k + 1]] < t)
            ++k;
        double t0 = run.time[valid[k]], t1 = run.time[valid[k + 1]];
        if (t < t0 || t > t1)
            continue;
        double h0 = run.height[valid[k]], h1 = run.height[valid[k + 1]];
        moved[i] = h0 + (h1 - h0) * (t - t0) / (t1 - t0);
    }
    run.height = std::move(moved);
    return run;
}

void split_holdout(const std::vector<Run>& runs, int every, std::vector<Run>& training,
                   std::vector<Run>& holdout) {
    int balls = 0;
    for (const Run& run : runs)
        (every > 1 && run.has_ball() && ++balls % every == 0 ? holdout : training).push_back(run);
}

// --- Least squares -------------------------------------------------------------------------------

namespace {

using Vector = std::vector<double>;
using Matrix = std::vector<Vector>;

// Solves A x = b by Gauss elimination (A is at most 7 x 7).
Vector solve(Matrix a, Vector b) {
    const size_t n = b.size();
    for (size_t i = 0; i < n; ++i) {
        size_t pivot = i;
        for (size_t r = i + 1; r < n; ++r)
            if (std::fabs(a[r][i]) > std::fabs(a[pivot][i]))
                pivot = r;
        std::swap(a[i], a[pivot]);
        std::swap(b[i], b[pivot]);
        if (a[i][i] == 0)
            throw Error("the dataset does not determine the coefficients");
        for (size_t r = i + 1; r < n; ++r) {
            double factor = a[r][i] / a[i][i];
            for (size_t c = i; c < n; ++c)
                a[r][c] -= factor * a[i][c];
            b[r] -= factor * b[i];
        }
    }
    for (size_t i = n; i-- > 0;) {
        for (size_t c = i + 1; c < n; ++c)
            b[i] -= a[i][c] * b[c];
        b[i] /= a[i][i];
    }
    return b;
}

// Unknowns of the fit: a few numbers shared by all runs and one number of its own per run.
struct Unknowns {
    Vector shared, own;
};
// Differences between model and measurement of run k.
using Residuals = std::function<Vector(size_t k, const Vector& shared, double own)>;

struct Solution {
    Unknowns x;
    double sum = 0;          // sum of the squared residuals
    size_t count = 0;        // how many residuals
    Matrix normal;           // the matrix S below at the solution; its inverse is the covariance
    std::vector<bool> felt;  // whether each shared unknown changes any residual at the solution
};

// Levenberg-Marquardt. The start velocity of a run changes only that run's residuals, so the normal
// equations are almost empty: a small block A for the shared unknowns, a diagonal D for the runs'
// own ones and a border B between them. Eliminating D leaves a system of at most 7 x 7:
//     S = A - B D^-1 B^T
// `scale` is the typical size of each shared unknown, `low` and `high` are its limits.
// A shared unknown that changes nothing at the moment (the top blower's lag while its strength is
// at its limit 0) keeps its value for that step; it is fitted on as soon as it matters again.
Solution least_squares(const Residuals& residuals, Unknowns x, const Vector& low,
                       const Vector& high, double own_scale, double own_limit) {
    const size_t n = x.shared.size(), runs = x.own.size();
    const Vector scale = x.shared;
    const double h = 1e-6;  // relative step of the numerical derivatives

    auto dot = [](const Vector& a, const Vector& b) {
        return std::inner_product(a.begin(), a.end(), b.begin(), 0.0);
    };
    auto residuals_of_all = [&](const Unknowns& u) {
        std::vector<Vector> all;
        for (size_t k = 0; k < runs; ++k)
            all.push_back(residuals(k, u.shared, u.own[k]));
        return all;
    };
    auto sum_of = [&](const std::vector<Vector>& all) {
        double sum = 0;
        for (const Vector& r : all)
            sum += dot(r, r);
        return sum;
    };

    std::vector<Vector> now = residuals_of_all(x);  // always those of s.x
    Solution s{x, sum_of(now), 0, {}, {}};
    double damping = 1e-3;
    for (int iteration = 0; iteration < 100; ++iteration) {
        // Derivatives of every residual, then the blocks A, B, D and the right-hand sides.
        Matrix A(n, Vector(n)), B(runs, Vector(n));
        Vector a(n), D(runs), d(runs);
        s.count = 0;
        for (size_t k = 0; k < runs; ++k) {
            const Vector& r = now[k];
            s.count += r.size();
            auto slope = [&](Vector moved) {
                for (size_t i = 0; i < r.size(); ++i)
                    moved[i] = (moved[i] - r[i]) / h;
                return moved;
            };
            Matrix J;
            for (size_t j = 0; j < n; ++j) {
                Vector shifted = s.x.shared;
                shifted[j] += h * scale[j];
                J.push_back(slope(residuals(k, shifted, s.x.own[k])));
            }
            for (size_t i = 0; i < n; ++i) {
                a[i] += dot(J[i], r);
                for (size_t j = 0; j < n; ++j)
                    A[i][j] += dot(J[i], J[j]);
            }
            if (own_scale > 0) {
                const Vector own = slope(residuals(k, s.x.shared, s.x.own[k] + h * own_scale));
                D[k] = dot(own, own);
                d[k] = dot(own, r);
                for (size_t i = 0; i < n; ++i)
                    B[k][i] = dot(J[i], own);
            }
        }

        s.felt.assign(n, true);
        for (size_t i = 0; i < n; ++i)
            s.felt[i] = A[i][i] > 0;

        auto eliminate = [&](double lambda, Vector& right) {
            Matrix S = A;
            right = a;
            for (size_t i = 0; i < n; ++i)
                S[i][i] *= 1 + lambda;
            for (size_t k = 0; k < runs; ++k) {
                if (D[k] == 0)
                    continue;
                for (size_t i = 0; i < n; ++i) {
                    double factor = B[k][i] / (D[k] * (1 + lambda));
                    right[i] -= factor * d[k];
                    for (size_t j = 0; j < n; ++j)
                        S[i][j] -= factor * B[k][j];
                }
            }
            for (size_t i = 0; i < n; ++i)
                if (!s.felt[i])
                    S[i][i] = 1;  // its row, column and right side are 0: the step leaves it alone
            return S;
        };
        Vector right;
        s.normal = eliminate(0, right);

        // Try steps, more careful each time, until one makes the sum smaller.
        double before = s.sum;
        bool better = false;
        while (!better && damping < 1e12) {
            const Vector step = solve(eliminate(damping, right), right);
            Unknowns next = s.x;
            for (size_t i = 0; i < n; ++i)
                next.shared[i] = std::clamp(next.shared[i] - step[i] * scale[i], low[i], high[i]);
            for (size_t k = 0; k < runs; ++k) {
                if (D[k] > 0) {
                    next.own[k] = std::clamp(
                        next.own[k] - own_scale * (d[k] - dot(B[k], step)) / (D[k] * (1 + damping)),
                        -own_limit, own_limit);
                }
            }
            std::vector<Vector> then = residuals_of_all(next);
            double sum = sum_of(then);
            better = sum < s.sum;
            if (better) {
                s.x = next;
                s.sum = sum;
                now = std::move(then);
                damping = std::max(damping / 10, 1e-12);
            } else {
                damping *= 10;
            }
        }
        if (!better || before - s.sum < 1e-10 * before)
            break;
    }
    return s;
}

// --- The two steps -------------------------------------------------------------------------------

// Median speed in the second half of every stretch with a constant wanted speed.
Vector steady_speeds(const std::vector<Run>& runs) {
    Vector speeds;
    for (const Run& run : runs) {
        if (run.test != "speed_sweep")
            continue;
        for (size_t begin = 0, end; begin < run.time.size(); begin = end) {
            for (end = begin;
                 end < run.time.size() && run.wanted_rpm[end] == run.wanted_rpm[begin];) {
                ++end;
            }
            if (end - begin >= 6) {
                speeds.push_back(median({run.bottom_rpm.begin() + begin + (end - begin) / 2,
                                         run.bottom_rpm.begin() + end}));
            }
        }
    }
    return speeds;
}

double first_height(const Run& run, size_t i = 0) {
    while (!std::isfinite(run.height[i]))
        ++i;
    return run.height[i];
}

// Height of the model minus the measured height, for samples begin..end.
Vector height_difference(const Model& model, const Run& run, double start_height,
                         double start_velocity, size_t begin, size_t end) {
    Vector out;
    out.reserve(end - begin);
    double bottom_effect = run.bottom_rpm[0];
    for (size_t i = 1; i <= begin; ++i) {
        const double rpm = run.bottom_rpm[i - 1];
        bottom_effect = rpm + (bottom_effect - rpm) *
                                  std::exp((run.time[i - 1] - run.time[i]) / model.tau_bottom);
    }
    // The rig's logs have ten samples a second. A ball or a blower that answers faster than that
    // needs smaller steps, or the replay swings up instead of settling.
    const double fastest =
        std::min({model.terminal_velocity / (2 * GRAVITY), model.tau_bottom, model.tau_top});
    Ball ball{start_height, start_velocity, run.top_power[begin], bottom_effect};
    for (size_t i = begin; i < end; ++i) {
        if (i > begin) {
            const Blowers applied{run.bottom_rpm[i - 1], run.top_power[i - 1]};
            const double dt = run.time[i] - run.time[i - 1];
            const int steps = std::max(1, static_cast<int>(std::ceil(dt / fastest)));
            for (int step = 0; step < steps; ++step)
                ball = rk4_step(model, ball, applied, applied, dt / steps);
        }
        if (std::isfinite(run.height[i]))
            out.push_back(ball.height - run.height[i]);
    }
    return out;
}

double first_velocity(const Model& m, const Run& run, size_t i = 0) {
    return m.steady_velocity(run.bottom_rpm[i] + m.top_rpm(run.top_power[i]));
}

// Noise of the measured heights: the ball's own motion hardly shows in second differences at camera
// speed, so what remains is noise (times sqrt 6). The median keeps outliers out.
double height_noise(const std::vector<Run>& runs) {
    Vector second;
    for (const Run& run : runs) {
        for (size_t i = 0; run.has_ball() && i + 2 < run.height.size(); ++i) {
            double x = run.height[i + 2] - 2 * run.height[i + 1] + run.height[i];
            if (std::isfinite(x))
                second.push_back(x);
        }
    }
    if (second.empty())
        return NaN;
    double middle = median(second);
    for (double& x : second)
        x = std::fabs(x - middle);
    return 1.4826 * median(second) / std::sqrt(6.0);
}

}  // namespace

// Lowest to highest throttle of the flights, as a share of the hover throttle.
constexpr double WHOLE_RANGE = 0.6;

FitResult fit_model(const std::vector<Run>& measured, double camera_delay_s, const Model& start) {
    FitResult fit;
    Model& model = fit.model = start;
    fit.height_noise = height_noise(measured);

    // 1. speed limits
    Vector speeds = steady_speeds(measured), flown;
    for (const Run& run : measured)
        if (run.test == "flight")
            flown.insert(flown.end(), run.bottom_rpm.begin(), run.bottom_rpm.end());
    // Flights that only hold the ball or move it slowly fit almost any gain. A fast sine uses the
    // whole range of the throttle: there the gain, the loss of a moving ball and the limits show.
    bool whole_range = false;
    if (!flown.empty()) {
        const auto [least, most] = std::minmax_element(flown.begin(), flown.end());
        whole_range = *most - *least > WHOLE_RANGE * median(flown);
        if (whole_range)
            speeds = {*least, *most};
        else
            fit.notes.push_back(
                "no flight uses the whole throttle: throttle_gain kept; fly a fast sine "
                "(sinir 30 50)");
    }
    if (speeds.size() >= 2) {
        model.bottom_min_rpm = *std::min_element(speeds.begin(), speeds.end());
        model.bottom_max_rpm = *std::max_element(speeds.begin(), speeds.end());
        fit.fitted = {"bottom_min_rpm", "bottom_max_rpm"};
    } else {
        fit.notes.push_back(
            "no speed sweep in the dataset: speed limits kept from the start values");
    }

    std::vector<Run> balls;
    for (const Run& run : measured)
        if (run.has_ball())
            balls.push_back(undo_delay(run, camera_delay_s));
    if (balls.empty())
        throw Error("the dataset has no run with ball heights; the ball cannot be fitted");

    // 2. ball; every run's start velocity is fitted too
    struct Wanted {
        double Model::*value;
        const char* name;
        double low, high;
        double guess = 0;  // where the search starts; 0: at the start value
    };
    std::vector<Wanted> wanted{{&Model::hover_rpm, "hover_rpm", 100, 50000},
                               {&Model::terminal_velocity, "terminal_velocity_mm_s", 300, 30000},
                               {&Model::tau_bottom, "tau_bottom_s", 0.02, 1}};
    if (whole_range) {
        wanted.push_back({&Model::throttle_gain, "throttle_gain", 0.1, 3, 0.5});
        wanted.push_back({&Model::moving_loss, "moving_loss_at_1_m_s", 0, 1, 0.05});
    }
    auto uses_top = [](const Run& r) {
        return *std::max_element(r.top_power.begin(), r.top_power.end()) > 0;
    };
    if (std::any_of(balls.begin(), balls.end(), uses_top)) {
        wanted.push_back({&Model::top_gain_rpm, "top_gain_rpm", 0, 50000});
        wanted.push_back({&Model::tau_top, "tau_top_s", 0.02, 5});
    } else {
        fit.notes.push_back(
            "the top blower is never on: its coefficients kept from the start values");
    }
    auto trial = [&](const Vector& x) {
        Model m = model;
        for (size_t i = 0; i < x.size(); ++i)
            m.*wanted[i].value = x[i];
        return m;
    };
    Unknowns x;
    Vector low, high;
    // The first guess of the hover throttle comes from the data: a ball that stays in the tube is
    // carried by about the median throttle. From a far guess the search can stop at a wrong answer.
    Vector throttles;
    for (const Run& run : balls)
        throttles.insert(throttles.end(), run.bottom_rpm.begin(), run.bottom_rpm.end());
    const double usual = median(throttles);
    for (const Wanted& w : wanted) {
        const double guess = w.value == &Model::hover_rpm ? usual : w.guess;
        x.shared.push_back(std::max(guess > 0 ? guess : start.*w.value, 1e-3));
        low.push_back(w.low);
        high.push_back(w.high);
    }
    for (const Run& run : balls)
        x.own.push_back(std::clamp(first_velocity(start, run), -3000.0, 3000.0));
    auto difference = [&](size_t k, const Vector& shared, double velocity) {
        Vector out = height_difference(trial(shared), balls[k], first_height(balls[k]), velocity, 0,
                                       balls[k].time.size());
        double offset = std::accumulate(out.begin(), out.end(), 0.0) / out.size();
        for (double& r : out)
            r -= offset;  // the unknown start height
        return out;
    };
    const Vector scale = x.shared;
    Solution s = least_squares(difference, x, low, high, 100, 3000);
    model = trial(s.x.shared);
    fit.height_rms = std::sqrt(s.sum / s.count);

    // How well the data determine each coefficient: covariance = S^-1 * variance.
    const size_t n = wanted.size();
    const double variance = s.sum / std::max<double>(1, double(s.count) - n - balls.size());
    Matrix covariance;
    for (size_t i = 0; i < n; ++i) {
        Vector unit(n);
        unit[i] = variance;
        covariance.push_back(solve(s.normal, unit));
    }
    for (size_t i = 0; i < n; ++i) {
        if (!s.felt[i]) {
            model.*wanted[i].value = start.*wanted[i].value;
            fit.notes.push_back(
                format("%s changes nothing in this dataset: kept from the start "
                       "values",
                       wanted[i].name));
            continue;
        }
        fit.fitted.push_back(wanted[i].name);
        if (s.x.shared[i] != 0) {  // of 0 there is no error in per cent (the model file is JSON)
            fit.relative_error[wanted[i].name] =
                std::sqrt(covariance[i][i]) * scale[i] / std::fabs(s.x.shared[i]);
        }
        for (size_t j = i + 1; j < n; ++j) {
            if (!s.felt[j])
                continue;
            double correlation = covariance[i][j] / std::sqrt(covariance[i][i] * covariance[j][j]);
            if (std::fabs(correlation) > 0.95) {
                fit.notes.push_back(
                    format("%s and %s are correlated (%+.2f): the dataset hardly tells them apart; "
                           "add a test that moves one of them alone",
                           wanted[i].name, wanted[j].name, correlation));
            }
        }
    }
    if (fit.mismatch() > 2) {
        fit.notes.push_back(format(
            "height error %.1f mm is %.1f times the measurement noise (%.1f mm): the rig does "
            "not follow the model well",
            fit.height_rms, fit.mismatch(), fit.height_noise));
    }
    try {
        model.check();
    } catch (const Error& error) {
        throw Error(std::string("the fitted coefficients are not usable: ") + error.what());
    }
    return fit;
}

double prediction_error(const Model& model, const std::vector<Run>& runs, double camera_delay_s,
                        double window_s) {
    constexpr double START_S = 0.2;
    double sum = 0;
    size_t count = 0;
    for (const Run& original : runs) {
        if (!original.has_ball())
            continue;
        const Run run = undo_delay(original, camera_delay_s);
        auto index_after = [&](size_t begin, double seconds) -> size_t {
            return std::upper_bound(run.time.begin(), run.time.end(), run.time[begin] + seconds) -
                   run.time.begin();
        };
        // What the motor did before the run is not known: wait until that no longer matters.
        for (size_t begin = index_after(0, 3 * model.tau_bottom), end; begin + 5 < run.time.size();
             begin = end) {
            end = index_after(begin, window_s);
            const size_t start_end = index_after(begin, START_S + 1e-6);
            std::deque<HeightSample> start;  // where and how fast the ball is at first
            for (size_t i = begin; i < start_end; ++i)
                if (std::isfinite(run.height[i]))
                    start.push_back({rounded(1000 * (run.time[i] - run.time[begin])), 0});
            if (end - begin < 5 || start.empty())
                continue;
            // The model flies the first moment from a guess; the straight line through what it is
            // off by corrects the guess. The air slows a wrong velocity down within that moment, so
            // one line corrects only a part of it: again until nothing changes.
            double height = first_height(run, begin), velocity = first_velocity(model, run, begin);
            double velocity_off = 1e9;
            for (int round = 0; round < 20 && std::fabs(velocity_off) > 1; ++round) {
                const Vector off =
                    height_difference(model, run, height, velocity, begin, start_end);
                double mean_off = 0, mean_t = 0;
                for (size_t i = 0; i < off.size(); ++i) {
                    start[i].second = off[i];
                    mean_off += off[i] / off.size();
                    mean_t += start[i].first / 1000.0 / off.size();
                }
                velocity_off = velocity_from_heights(start);
                height -= mean_off - velocity_off * mean_t;
                velocity -= velocity_off;
            }
            for (double error : height_difference(model, run, height, velocity, begin, end)) {
                sum += error * error;
                ++count;
            }
        }
    }
    if (count == 0)
        throw Error("no run with ball heights to check the prediction on");
    return std::sqrt(sum / count);
}

std::string FitResult::json() const {
    std::string errors, words;
    for (auto& [name, error] : relative_error)
        errors += format("%s\"%s\": %.4f", errors.empty() ? "" : ", ", name.c_str(), error);
    for (auto& note : notes)
        words += (words.empty() ? "\"" : ", \"") + note + "\"";
    return format(
        "{\n    \"height_rms_mm\": %.3f,\n    \"height_noise_mm\": %.3f,\n"
        "    \"relative_error\": {%s},\n    \"notes\": [%s]\n  }",
        height_rms, height_noise, errors.c_str(), words.c_str());
}

}  // namespace m4
