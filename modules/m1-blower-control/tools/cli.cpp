#include "cli.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <ctime>

namespace fs = std::filesystem;

namespace m1 {

Options::Options(const std::vector<std::string>& args, const std::vector<std::string>& with_value,
                 const std::vector<std::string>& flags) {
    auto is_in = [](const std::vector<std::string>& list, const std::string& name) {
        return std::find(list.begin(), list.end(), name) != list.end();
    };
    for (size_t i = 0; i < args.size(); ++i) {
        if (is_in(flags, args[i])) {
            values_[args[i]] = "";
        } else if (is_in(with_value, args[i])) {
            if (i + 1 >= args.size())
                throw UsageError(args[i] + " needs a value");
            values_[args[i]] = args[i + 1];
            ++i;
        } else {
            throw UsageError("unknown option " + args[i]);
        }
    }
}

std::string Options::get(const std::string& name, const std::string& otherwise) const {
    const auto found = values_.find(name);
    return found == values_.end() ? otherwise : found->second;
}

double Options::number(const std::string& name, double otherwise) const {
    if (!has(name))
        return otherwise;
    const std::string text = get(name);
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (text.empty() || *end || !std::isfinite(value))
        throw UsageError(name + " needs a number");
    return value;
}

int Options::integer(const std::string& name, int otherwise) const {
    const double value = number(name, otherwise);
    if (value != std::floor(value) || std::fabs(value) > 1e9)
        throw UsageError(name + " needs a whole number");
    return static_cast<int>(value);
}

std::unique_ptr<Link> open_link(const Options& options, double gain, bool paced) {
    if (options.has("--port"))
        return std::make_unique<SerialBoard>(options.get("--port"), options.integer("--baud", 115200));
    return std::make_unique<VirtualBoard>(gain, paced);
}

std::string time_stamp() {
    const std::time_t now = std::time(nullptr);
    char text[32];
    std::strftime(text, sizeof text, "%Y-%m-%d_%H-%M-%S", std::localtime(&now));
    return text;
}

std::string system_name() {
#if defined(_WIN32)
    return "Windows";
#elif defined(__APPLE__)
    return "macOS";
#else
    return "Linux";
#endif
}

fs::path module_folder() { return fs::path(M1_MODULE_DIR); }
fs::path generated_folder() { return module_folder() / "reports" / "generated"; }

}  // namespace m1
