// Small tools used everywhere in M2.
#pragma once
#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace m2 {

namespace fs = std::filesystem;

constexpr double NaN = std::numeric_limits<double>::quiet_NaN();
constexpr double PI = 3.14159265358979323846;

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::string format(const char* pattern, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

// Seconds on the monotonic clock of this program (starts near 0).
double now_s();
void sleep_until(double t_s);
std::string time_stamp();  // 2026-12-22_18-05-00, safe in file names on every system

std::string read_file(const fs::path& path);
void write_file(const fs::path& path, const std::string& text);

double median(std::vector<double> values);                // NaN when empty
double percentile(std::vector<double> values, double p);  // linear between the ranks

// A JSON value as a tree, read with the contract's parser. Keys keep their order.
struct Json {
    enum Kind { NONE, BOOLEAN, NUMBER, TEXT, ARRAY, OBJECT } kind = NONE;
    double number = 0;
    std::string text;
    std::vector<Json> items;
    std::vector<std::pair<std::string, Json>> members;

    static Json parse(const std::string& source);  // throws Error
    const Json* find(const std::string& key) const;
    const Json& at(const std::string& key) const;  // throws Error naming the key
    void merge(const Json& over);                  // objects key by key, everything else replaced

    double num(const std::string& key) const;
    double num_or(const std::string& key, double fallback) const;
    int whole(const std::string& key) const { return static_cast<int>(std::lround(num(key))); }
    std::string str_or(const std::string& key, const std::string& fallback) const;
    std::vector<double> numbers(const std::string& key) const;
};

}  // namespace m2
