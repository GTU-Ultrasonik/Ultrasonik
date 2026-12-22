// A small test runner that writes the evidence: every measured value against its limit, and plots.
#pragma once
#include <functional>

#include "view.hpp"

namespace m2test {

struct Test {
    std::string requirement, name;
    std::function<void()> body;
};
void add(const std::string& requirement, const std::string& name, std::function<void()> body);

// Records a measured value for the report; the test fails when the limit is not kept.
// `op` is one of < <= > >= ==.
void measured(const std::string& what, double value, const char* op, double limit,
              const std::string& unit);
void check(bool ok, const std::string& what);  // the test fails when it is false
void skip(const std::string& why);             // ends the test
void plot(const std::string& name, const std::string& title, const std::vector<double>& t,
          const std::vector<m2::Series>& series);

int run_all(const std::string& only);  // the exit code; writes reports/generated/test_report.md

}  // namespace m2test
