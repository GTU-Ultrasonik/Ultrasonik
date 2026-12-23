// The characterization dataset: a folder with dataset.csv (the shared contract's format, the file M4 fits its
// model from), M1's own summaries, meta.json and plots.
#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace m1 {

inline const std::string FORMAT_VERSION = "m1-dataset/0.2";
inline const std::string CONTRACT_FILE = "dataset.csv";
// shared/contract/protocol.md, "Characterization dataset"
inline const std::string CONTRACT_HEADER =
    "t_ms,test,run,cmd_rpm,top_level,direct_pwm_pm,rpm,bottom_power_pm,top_power_pm,m1_state,height_mm,height_valid";

constexpr int REPEATS = 3;
extern const std::vector<int> CURVE_POWERS;            // speed_curve: direct power, per mille
extern const std::vector<int> SPINUP_PERCENT;          // spin_up: targets, % of the highest speed
extern const std::vector<std::pair<int, int>> STEPS;   // speed_step: from and to, % of the highest speed
constexpr int TOP_LEVELS = 4;

using Row = std::vector<std::string>;
using Table = std::vector<Row>;
// The summary files and their columns, in the order they are written.
extern const std::vector<std::pair<std::string, std::string>> SUMMARIES;

struct Dataset {
    std::map<std::string, Table> summaries;  // by file name, without the header
    Table samples;                           // rows of dataset.csv
};

using Meta = std::vector<std::pair<std::string, std::string>>;  // key and value as JSON text
std::string json_text(const std::string& text);                 // a JSON string
// The members of one JSON object with their values as JSON text; empty when the text is not an object.
Meta json_members(const std::string& text);
std::string member(const Meta& members, const std::string& key);  // "" when missing

Row split(const std::string& line, char separator = ',');
Table read_csv(const std::filesystem::path& path);  // with the header; empty when there is no such file

// Highest run number already in the folder's dataset.csv (0 if none).
int last_run(const std::filesystem::path& folder);
// append: the ball plan after the blower plan, new rows are added to the folder's files.
void write_dataset(const std::filesystem::path& folder, const Dataset& data, Meta meta, bool append);
// The problems of a dataset folder; empty when it is valid.
std::vector<std::string> validate(const std::filesystem::path& folder);
std::vector<std::string> validate_samples(const std::filesystem::path& folder);  // only dataset.csv
std::vector<std::string> write_plots(const std::filesystem::path& folder);       // returns the file names

}  // namespace m1
