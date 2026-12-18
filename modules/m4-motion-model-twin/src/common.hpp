// Small things every part of M4 uses: text formatting, errors and setting values.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace m4 {

// printf into a std::string.
template <class... Args>
std::string format(const char* pattern, Args... args) {
    std::string out(std::snprintf(nullptr, 0, pattern, args...), '\0');
    std::snprintf(out.data(), out.size() + 1, pattern, args...);
    return out;
}

// A file, message or setting that cannot be used; what() says why.
struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Value of a setting as it arrives in a command or a TOML file: nothing, yes/no, whole number,
// decimal number or text.
using Value = std::variant<std::monostate, bool, long long, double, std::string>;

// Reads a number (whole or decimal) from a value; false when it is not a finite number.
inline bool to_number(const Value& value, double& out) {
    if (auto whole = std::get_if<long long>(&value))
        out = static_cast<double>(*whole);
    else if (auto decimal = std::get_if<double>(&value))
        out = *decimal;
    else
        return false;
    return std::isfinite(out);
}

std::string show(const Value& value);  // text for messages: 0.2, 'sine', True (in messages.cpp)

// The last item that has started by time t (the items are in order of their start time).
template <class Item>
const Item& active_at(const std::vector<Item>& items, double t) {
    for (auto item = items.rbegin(); item != items.rend(); ++item)
        if (t >= item->start)
            return *item;
    return items.front();
}

inline long long rounded(double x) {
    return std::llrint(x);
}
inline int round_half_up(double x) {
    return static_cast<int>(std::floor(x + 0.5));
}

}  // namespace m4
