// What the commands of the m1 program share.
#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "link.hpp"

namespace m1 {

// A wrong command line: the message is shown with a hint to `m1 help`, exit code 2.
struct UsageError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class Options {
public:
    // with_value: options followed by a value; flags: options that stand alone. Anything else is a UsageError.
    Options(const std::vector<std::string>& args, const std::vector<std::string>& with_value,
            const std::vector<std::string>& flags);
    bool has(const std::string& name) const { return values_.count(name) > 0; }
    std::string get(const std::string& name, const std::string& otherwise = "") const;
    double number(const std::string& name, double otherwise) const;
    int integer(const std::string& name, int otherwise) const;

private:
    std::map<std::string, std::string> values_;
};

// --port (and --baud): the real board; without it the virtual board, paced: in real time.
std::unique_ptr<Link> open_link(const Options& options, double gain, bool paced);

std::string time_stamp();                  // 2026-12-04_10-30-00
std::string system_name();                 // Linux, Windows, macOS
std::filesystem::path module_folder();     // modules/m1-blower-control
std::filesystem::path generated_folder();  // its reports/generated (not committed)

int demo_command(const std::vector<std::string>& args);
int manual_command(const std::vector<std::string>& args);
int report_command(const std::vector<std::string>& args);

}  // namespace m1
