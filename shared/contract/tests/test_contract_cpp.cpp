// T5.1 (C++ side): reads test_vectors/vectors.json and checks that the C/C++
// header produces and accepts exactly the bytes the Python module does.
// Build and run (Windows/MinGW and Linux):
//   g++ -std=c++17 -Wall -Wextra -Werror -I../cpp test_contract_cpp.cpp -o test_contract_cpp
//   ./test_contract_cpp ../test_vectors/vectors.json
#include "ultrasonik_contract.h"
#include "uc_results.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

// ---------- minimal JSON reader (enough for the vector file) ----------
struct J {
    enum K { NUL, BOOL, NUM, STR, ARR, OBJ } k = NUL;
    bool b = false;
    double num = 0;
    std::string raw; // number text (exact for 64-bit integers)
    std::string s;
    std::vector<J> a;
    std::map<std::string, J> o;
    const J &operator[](const std::string &key) const
    {
        auto it = o.find(key);
        if (it == o.end()) { std::fprintf(stderr, "missing key %s\n", key.c_str()); std::exit(2); }
        return it->second;
    }
    unsigned long long u64() const { return std::strtoull(raw.c_str(), nullptr, 10); }
    long long i64() const { return std::strtoll(raw.c_str(), nullptr, 10); }
};

struct P {
    const std::string &t;
    size_t i = 0;
    void ws() { while (i < t.size() && (t[i] == ' ' || t[i] == '\n' || t[i] == '\r' || t[i] == '\t')) i++; }
    J val()
    {
        ws();
        J v;
        char c = t[i];
        if (c == '{') {
            v.k = J::OBJ; i++; ws();
            if (t[i] == '}') { i++; return v; }
            for (;;) {
                ws(); std::string key = str(); ws(); i++; // ':'
                v.o[key] = val(); ws();
                if (t[i++] == '}') return v;
            }
        }
        if (c == '[') {
            v.k = J::ARR; i++; ws();
            if (t[i] == ']') { i++; return v; }
            for (;;) {
                v.a.push_back(val()); ws();
                if (t[i++] == ']') return v;
            }
        }
        if (c == '"') { v.k = J::STR; v.s = str(); return v; }
        if (t.compare(i, 4, "true") == 0) { v.k = J::BOOL; v.b = true; i += 4; return v; }
        if (t.compare(i, 5, "false") == 0) { v.k = J::BOOL; i += 5; return v; }
        if (t.compare(i, 4, "null") == 0) { i += 4; return v; }
        size_t s0 = i;
        while (i < t.size() && (isdigit((unsigned char)t[i]) || t[i] == '-' || t[i] == '+' || t[i] == '.' ||
                                t[i] == 'e' || t[i] == 'E'))
            i++;
        v.k = J::NUM; v.raw = t.substr(s0, i - s0); v.num = std::strtod(v.raw.c_str(), nullptr);
        return v;
    }
    std::string str()
    {
        std::string out;
        i++; // opening quote
        while (t[i] != '"') {
            if (t[i] == '\\') i++;
            out += t[i++];
        }
        i++;
        return out;
    }
};

static std::vector<uint8_t> unhex(const std::string &h)
{
    std::vector<uint8_t> v;
    for (size_t i = 0; i + 1 < h.size(); i += 2) v.push_back((uint8_t)std::strtoul(h.substr(i, 2).c_str(), nullptr, 16));
    return v;
}
static std::string tohex(const uint8_t *p, size_t n)
{
    static const char *d = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; i++) { s += d[p[i] >> 4]; s += d[p[i] & 15]; }
    return s;
}

static int failures = 0, checks = 0;
#define CHECK(cond, ...)                                                                  \
    do {                                                                                  \
        checks++;                                                                         \
        if (!(cond)) { failures++; std::printf("FAIL %s:%d ", __FILE__, __LINE__);       \
                       std::printf(__VA_ARGS__); std::printf("\n"); }                    \
    } while (0)

// pack the payload of one vector from its field map; returns the payload length
static uint8_t pack(const std::string &name, const J &f, uint8_t *p)
{
    if (name == "height") {
        uc_height_t m{(int16_t)f["raw_mm"].i64(), (int16_t)f["filt_mm"].i64(), (int16_t)f["vel_mm_s"].i64(),
                      (uint8_t)f["flags"].u64(), (uint32_t)f["frame_no"].u64(), (uint64_t)f["capture_us"].u64(),
                      (uint16_t)f["fps_x10"].u64()};
        return uc_pack_height(p, &m);
    }
    if (name == "fan_cmd") {
        uc_fan_cmd_t m{(uint16_t)f["bottom_rpm"].u64(), (uint8_t)f["top_level"].u64(), (uint8_t)f["flags"].u64()};
        return uc_pack_fan_cmd(p, &m);
    }
    if (name == "fan_config") {
        uc_fan_config_t m{(uint16_t)f["kp_x1000"].u64(), (uint16_t)f["ki_x1000"].u64(),
                          (uint16_t)f["rate_rpm_s"].u64(), (uint16_t)f["power_limit_pm"].u64()};
        return uc_pack_fan_config(p, &m);
    }
    if (name == "fan_state") {
        uc_fan_state_t m{(uint16_t)f["bottom_rpm"].u64(), (uint16_t)f["bottom_power_pm"].u64(),
                         (uint16_t)f["top_power_pm"].u64(), (uint8_t)f["state"].u64(),
                         (uint8_t)f["fault_code"].u64(), (uint32_t)f["echo_seq"].u64()};
        return uc_pack_fan_state(p, &m);
    }
    if (name == "game_in") {
        uc_game_in_t m{(int16_t)f["ball_mm"].i64(), (int16_t)f["range_lo_mm"].i64(), (int16_t)f["range_hi_mm"].i64(),
                       (uint8_t)f["game_enabled"].u64(), (uint8_t)f["obstacle_speed"].u64()};
        return uc_pack_game_in(p, &m);
    }
    if (name == "sim_ctrl") {
        uc_sim_ctrl_t m{(uint8_t)f["flags"].u64()};
        return uc_pack_sim_ctrl(p, &m);
    }
    if (name == "game_out") {
        uc_game_out_t m{(uint8_t)f["zone"].u64(), (uint8_t)f["in_zone"].u64(), (uint8_t)f["phase"].u64(),
                        (uint16_t)f["score"].u64(), (uint16_t)f["knob_pm"].u64()};
        return uc_pack_game_out(p, &m);
    }
    return 0;
}

// unpack and compare every field with the vector
static bool unpack_equal(const std::string &name, const uc_frame_t &fr, const J &f)
{
    if (name == "height") {
        uc_height_t m;
        return uc_unpack_height(fr.payload, fr.len, &m) && m.raw_mm == f["raw_mm"].i64() &&
               m.filt_mm == f["filt_mm"].i64() && m.vel_mm_s == f["vel_mm_s"].i64() && m.flags == f["flags"].u64() &&
               m.frame_no == f["frame_no"].u64() && m.capture_us == f["capture_us"].u64() &&
               m.fps_x10 == f["fps_x10"].u64();
    }
    if (name == "fan_cmd") {
        uc_fan_cmd_t m;
        return uc_unpack_fan_cmd(fr.payload, fr.len, &m) && m.bottom_rpm == f["bottom_rpm"].u64() &&
               m.top_level == f["top_level"].u64() && m.flags == f["flags"].u64();
    }
    if (name == "fan_config") {
        uc_fan_config_t m;
        return uc_unpack_fan_config(fr.payload, fr.len, &m) && m.kp_x1000 == f["kp_x1000"].u64() &&
               m.ki_x1000 == f["ki_x1000"].u64() && m.rate_rpm_s == f["rate_rpm_s"].u64() &&
               m.power_limit_pm == f["power_limit_pm"].u64();
    }
    if (name == "fan_state") {
        uc_fan_state_t m;
        return uc_unpack_fan_state(fr.payload, fr.len, &m) && m.bottom_rpm == f["bottom_rpm"].u64() &&
               m.bottom_power_pm == f["bottom_power_pm"].u64() && m.top_power_pm == f["top_power_pm"].u64() &&
               m.state == f["state"].u64() && m.fault_code == f["fault_code"].u64() &&
               m.echo_seq == f["echo_seq"].u64();
    }
    if (name == "game_in") {
        uc_game_in_t m;
        return uc_unpack_game_in(fr.payload, fr.len, &m) && m.ball_mm == f["ball_mm"].i64() &&
               m.range_lo_mm == f["range_lo_mm"].i64() && m.range_hi_mm == f["range_hi_mm"].i64() &&
               m.game_enabled == f["game_enabled"].u64() && m.obstacle_speed == f["obstacle_speed"].u64();
    }
    if (name == "sim_ctrl") {
        uc_sim_ctrl_t m;
        return uc_unpack_sim_ctrl(fr.payload, fr.len, &m) && m.flags == f["flags"].u64();
    }
    if (name == "game_out") {
        uc_game_out_t m;
        return uc_unpack_game_out(fr.payload, fr.len, &m) && m.zone == f["zone"].u64() &&
               m.in_zone == f["in_zone"].u64() && m.phase == f["phase"].u64() && m.score == f["score"].u64() &&
               m.knob_pm == f["knob_pm"].u64();
    }
    return false;
}

static const char *seq_name(uc_seq_result_t r)
{
    return r == UC_SEQ_NEW ? "new" : r == UC_SEQ_NEW_SESSION ? "new_session" : "old";
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "../test_vectors/vectors.json";
    std::ifstream in(path, std::ios::binary);
    if (!in) { std::fprintf(stderr, "cannot open %s\n", path); return 2; }
    std::stringstream ss;
    ss << in.rdbuf();
    std::string text = ss.str();
    P parser{text};
    J root = parser.val();

    // CRC check value
    const char *chk = "123456789";
    CHECK(uc_crc16((const uint8_t *)chk, 9) == 0x29B1u, "crc check");
    CHECK(uc_crc16((const uint8_t *)chk, 9) == (uint16_t)root["crc_check"]["crc"].u64(), "crc vs vector");

    // every frame: encode -> same bytes; decode -> same values
    for (const J &v : root["frames"].a) {
        const std::string &name = v["name"].s;
        uint8_t payload[UC_MAX_PAYLOAD], out[UC_MAX_FRAME];
        uint8_t len = pack(name, v["fields"], payload);
        size_t n = uc_encode_frame(out, (uint8_t)v["type"].u64(), (uint32_t)v["session"].u64(),
                                   (uint32_t)v["seq"].u64(), payload, len);
        CHECK(tohex(out, n) == v["hex"].s, "encode %s seq %s", name.c_str(), v["seq"].raw.c_str());

        uc_decoder_t d;
        uc_decoder_init(&d);
        uc_frame_t fr;
        int got = 0;
        for (uint8_t b : unhex(v["hex"].s))
            if (uc_decoder_feed(&d, b, &fr)) {
                got++;
                CHECK(fr.type == v["type"].u64() && fr.session == v["session"].u64() && fr.seq == v["seq"].u64(),
                      "header %s", name.c_str());
                CHECK(unpack_equal(name, fr, v["fields"]), "fields %s seq %s", name.c_str(), v["seq"].raw.c_str());
            }
        CHECK(got == 1, "one frame for %s", name.c_str());
    }

    // streams: garbage, bad CRC, bad length, duplicates, restarted sessions
    for (const J &s : root["streams"].a) {
        uc_decoder_t d;
        uc_decoder_init(&d);
        uc_seq_track_t tr = {false, 0, 0};
        uc_frame_t fr;
        size_t k = 0;
        bool ok = true;
        auto take = [&](const uc_frame_t &f) {
            const char *r = seq_name(uc_seq_accept(&tr, f.session, f.seq));
            if (k >= s["expect"].a.size()) { ok = false; return; }
            const J &e = s["expect"].a[k++];
            if (f.type != e["type"].u64() || f.session != e["session"].u64() || f.seq != e["seq"].u64() ||
                e["seq_result"].s != r)
                ok = false;
        };
        for (uint8_t b : unhex(s["hex"].s)) {
            if (uc_decoder_feed(&d, b, &fr)) {
                take(fr);
                while (uc_decoder_poll(&d, &fr)) take(fr);
            }
        }
        CHECK(ok && k == s["expect"].a.size(), "stream %s: frames/sequence", s["name"].s.c_str());
        CHECK(d.crc_errors == s["crc_errors"].u64(), "stream %s: crc errors %u", s["name"].s.c_str(),
              (unsigned)d.crc_errors);
    }

    // 1000 corrupted frames: none accepted
    int accepted = 0, total = 0;
    for (const J &c : root["corrupted"].a) {
        uc_decoder_t d;
        uc_decoder_init(&d);
        uc_frame_t fr;
        for (uint8_t b : unhex(c.s))
            if (uc_decoder_feed(&d, b, &fr)) accepted++;
        total++;
    }
    CHECK(total == 1000 && accepted == 0, "corrupted: %d of %d accepted", accepted, total);

    // unpack refuses a wrong length
    uc_fan_cmd_t fc;
    uint8_t three[3] = {0, 0, 0};
    CHECK(!uc_unpack_fan_cmd(three, 3, &fc), "wrong length refused");

    std::printf("contract C++: %d checks, %d failures\n", checks, failures);
    char v[96];
    std::snprintf(v, sizeof v, "%d checks, %d failures; %d of %d corrupted rejected", checks, failures,
                  total - accepted, total);
    res_record("R5.1", "contract_cpp_vectors", "the C++ build produces and accepts exactly the vector bytes", v,
               failures == 0, "C++17 compiler on the same header the boards use");
    return failures ? 1 : 0;
}
