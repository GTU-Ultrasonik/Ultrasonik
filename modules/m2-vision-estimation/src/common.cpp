#include "common.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>
#include <thread>

#include "uc_json.h"

namespace m2 {

std::string format(const char* pattern, ...) {
    va_list args, again;
    va_start(args, pattern);
    va_copy(again, args);
    const int n = std::vsnprintf(nullptr, 0, pattern, args);
    va_end(args);
    std::string out(static_cast<size_t>(std::max(n, 0)), '\0');
    std::vsnprintf(out.data(), out.size() + 1, pattern, again);
    va_end(again);
    return out;
}

namespace {
using Clock = std::chrono::steady_clock;
const Clock::time_point program_start = Clock::now();
}  // namespace

double now_s() {
    return std::chrono::duration<double>(Clock::now() - program_start).count();
}

void sleep_until(double t_s) {
    std::this_thread::sleep_until(program_start + std::chrono::duration_cast<Clock::duration>(
                                                      std::chrono::duration<double>(t_s)));
}

std::string time_stamp() {
    const std::time_t t = std::time(nullptr);
    char text[32];
    std::strftime(text, sizeof text, "%Y-%m-%d_%H-%M-%S", std::localtime(&t));
    return text;
}

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw Error("cannot read " + path.string());
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

void write_file(const fs::path& path, const std::string& text) {
    if (path.has_parent_path())
        fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text;
    if (!out)
        throw Error("cannot write " + path.string());
}

double median(std::vector<double> values) {
    return percentile(std::move(values), 50);
}

double percentile(std::vector<double> values, double p) {
    if (values.empty())
        return NaN;
    std::sort(values.begin(), values.end());
    const double rank = p / 100 * static_cast<double>(values.size() - 1);
    const size_t low = static_cast<size_t>(rank), high = std::min(low + 1, values.size() - 1);
    return values[low] + (rank - static_cast<double>(low)) * (values[high] - values[low]);
}

namespace {

Json tree(const uj_doc& doc, int i) {
    Json out;
    switch (doc.tok[i].type) {
        case UJ_FALSE:
        case UJ_TRUE:
            out.kind = Json::BOOLEAN;
            out.number = uj_bool(&doc, i);
            break;
        case UJ_NUM:
            out.kind = Json::NUMBER;
            out.number = uj_num(&doc, i);
            break;
        case UJ_STR: {
            out.kind = Json::TEXT;
            std::string buffer(doc.tok[i].len + 1, '\0');
            const int n = uj_str(&doc, i, buffer.data(), buffer.size());
            out.text = buffer.substr(0, static_cast<size_t>(std::max(n, 0)));
            break;
        }
        case UJ_ARR:
            out.kind = Json::ARRAY;
            for (int k = uj_first(&doc, i); k >= 0; k = uj_next_item(&doc, i, k))
                out.items.push_back(tree(doc, k));
            break;
        case UJ_OBJ:
            out.kind = Json::OBJECT;
            for (int k = uj_first(&doc, i); k >= 0; k = uj_next_key(&doc, i, k))
                out.members.emplace_back(tree(doc, k).text, tree(doc, k + 1));
            break;
        default:
            break;
    }
    return out;
}

}  // namespace

Json Json::parse(const std::string& source) {
    std::vector<uj_tok> tokens(source.size() + 1);  // a value needs at least one character
    uj_doc doc;
    const uj_err error = uj_parse(&doc, source.data(), source.size(), tokens.data(),
                                  static_cast<uint32_t>(tokens.size()));
    if (error != UJ_OK)
        throw Error(std::string("not JSON: ") + uj_err_name(error));
    return tree(doc, 0);
}

const Json* Json::find(const std::string& key) const {
    for (const auto& [name, value] : members)
        if (name == key)
            return &value;
    return nullptr;
}

const Json& Json::at(const std::string& key) const {
    if (const Json* value = find(key))
        return *value;
    throw Error("setting '" + key + "' is missing");
}

void Json::merge(const Json& over) {
    for (const auto& [name, value] : over.members) {
        Json* mine = const_cast<Json*>(find(name));
        if (!mine)
            members.emplace_back(name, value);
        else if (mine->kind == OBJECT && value.kind == OBJECT)
            mine->merge(value);
        else
            *mine = value;
    }
}

double Json::num(const std::string& key) const {
    const Json& value = at(key);
    if (value.kind != NUMBER && value.kind != BOOLEAN)
        throw Error("setting '" + key + "' must be a number");
    return value.number;
}

double Json::num_or(const std::string& key, double fallback) const {
    const Json* value = find(key);
    return value && value->kind != NONE ? num(key) : fallback;
}

std::string Json::str_or(const std::string& key, const std::string& fallback) const {
    const Json* value = find(key);
    return value && value->kind == TEXT ? value->text : fallback;
}

std::vector<double> Json::numbers(const std::string& key) const {
    std::vector<double> out;
    for (const Json& item : at(key).items)
        out.push_back(item.number);
    return out;
}

}  // namespace m2
