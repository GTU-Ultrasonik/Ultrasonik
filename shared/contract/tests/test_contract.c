/*
 * T5.1: contract tests in C (replaces the Python tests).
 *
 *   test_contract <test_vectors dir> [repo root]
 *
 * Serial frames: every vector frame encodes to the vector bytes and decodes to its fields;
 * streams, sequence rules, 1000 corrupted frames, byte-by-byte feeding. JSON messages: good
 * vectors are valid and re-encode to the same bytes, bad vectors are refused with the same
 * reason, malformed datagrams are refused. Parameter table, M3's range table, file formats,
 * and the generated tables against the hand-written serial header.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uc_files.h"
#include "uc_json.h"
#include "uc_msg.h"
#include "uc_results.h"
#include "uc_tables.h"
#include "uc_test.h"
#include "ultrasonik_contract.h"

static char *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("cannot open %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = (char *)malloc((size_t)sz + 1);
    *n = fread(b, 1, (size_t)sz, f);
    b[*n] = '\0';
    fclose(f);
    return b;
}

static size_t unhex(const uj_doc *d, int tok, uint8_t *out, size_t cap)
{
    char s[8192];
    int n = uj_str(d, tok, s, sizeof s);
    size_t k = 0;
    for (int i = 0; i + 1 < n && k < cap; i += 2) {
        unsigned v;
        sscanf(s + i, "%2x", &v);
        out[k++] = (uint8_t)v;
    }
    return k;
}

static uint64_t field_u64(const uj_doc *d, int obj, const char *key)
{
    int v = uj_get(d, obj, key);
    size_t n;
    const char *r = uj_raw(d, v, &n);
    char tmp[32];
    memcpy(tmp, r, n);
    tmp[n] = '\0';
    return tmp[0] == '-' ? (uint64_t)strtoll(tmp, NULL, 10) : strtoull(tmp, NULL, 10);
}

/* Packs a vector's fields with the C header (which is the code the boards run). */
static size_t pack(const char *name, const uj_doc *d, int f, uint8_t *p, uint8_t *type)
{
#define U(k) field_u64(d, f, k)
    if (!strcmp(name, "height")) {
        uc_height_t m = {(int16_t)U("raw_mm"), (int16_t)U("filt_mm"), (int16_t)U("vel_mm_s"), (uint8_t)U("flags"),
                         (uint32_t)U("frame_no"), U("capture_us"), (uint16_t)U("fps_x10")};
        *type = UC_HEIGHT;
        return uc_pack_height(p, &m);
    }
    if (!strcmp(name, "fan_cmd")) {
        uc_fan_cmd_t m = {(uint16_t)U("bottom_rpm"), (uint8_t)U("top_level"), (uint8_t)U("flags")};
        *type = UC_FAN_CMD;
        return uc_pack_fan_cmd(p, &m);
    }
    if (!strcmp(name, "fan_config")) {
        uc_fan_config_t m = {(uint16_t)U("kp_x1000"), (uint16_t)U("ki_x1000"), (uint16_t)U("rate_rpm_s"),
                             (uint16_t)U("power_limit_pm")};
        *type = UC_FAN_CONFIG;
        return uc_pack_fan_config(p, &m);
    }
    if (!strcmp(name, "fan_state")) {
        uc_fan_state_t m = {(uint16_t)U("bottom_rpm"), (uint16_t)U("bottom_power_pm"), (uint16_t)U("top_power_pm"),
                            (uint8_t)U("state"), (uint8_t)U("fault_code"), (uint32_t)U("echo_seq")};
        *type = UC_FAN_STATE;
        return uc_pack_fan_state(p, &m);
    }
    if (!strcmp(name, "game_in")) {
        uc_game_in_t m = {(int16_t)U("ball_mm"), (int16_t)U("range_lo_mm"), (int16_t)U("range_hi_mm"),
                          (uint8_t)U("game_enabled"), (uint8_t)U("obstacle_speed")};
        *type = UC_GAME_IN;
        return uc_pack_game_in(p, &m);
    }
    if (!strcmp(name, "game_out")) {
        uc_game_out_t m = {(uint8_t)U("zone"), (uint8_t)U("in_zone"), (uint8_t)U("phase"), (uint16_t)U("score"),
                           (uint16_t)U("knob_pm")};
        *type = UC_GAME_OUT;
        return uc_pack_game_out(p, &m);
    }
    if (!strcmp(name, "sim_ctrl")) {
        uc_sim_ctrl_t m = {(uint8_t)U("flags")};
        *type = UC_SIM_CTRL;
        return uc_pack_sim_ctrl(p, &m);
    }
#undef U
    return 0;
}

static uj_tok vt[1 << 16];

static void serial_tests(const char *dir)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/vectors.json", dir);
    size_t n;
    char *text = slurp(path, &n);
    uj_doc d;
    UT_CASE("contract: vectors.json parses") { UT_CHECK(uj_parse(&d, text, n, vt, 1 << 16) == UJ_OK); }

    UT_CASE("R5.1 CRC-16/CCITT-FALSE check value") {
        UT_CHECK(uc_crc16((const uint8_t *)"123456789", 9) == 0x29B1u);
        UT_CHECK(field_u64(&d, uj_get(&d, 0, "crc_check"), "crc") == 0x29B1u);
    }

    int frames = uj_get(&d, 0, "frames");
    UT_CASE("R5.1 every vector frame encodes to the vector bytes and decodes to its fields") {
        int count = 0;
        for (int it = uj_first(&d, frames); it >= 0; it = uj_next_item(&d, frames, it), count++) {
            char name[32];
            uj_str(&d, uj_get(&d, it, "name"), name, sizeof name);
            uint8_t p[UC_MAX_PAYLOAD], f[UC_MAX_FRAME], want[UC_MAX_FRAME], type = 0;
            size_t len = pack(name, &d, uj_get(&d, it, "fields"), p, &type);
            size_t fl = uc_encode_frame(f, type, (uint32_t)field_u64(&d, it, "session"),
                                        (uint32_t)field_u64(&d, it, "seq"), p, (uint8_t)len);
            size_t wl = unhex(&d, uj_get(&d, it, "hex"), want, sizeof want);
            UT_CHECKF(fl == wl && memcmp(f, want, fl) == 0, "%s bytes differ", name);
            /* decode the vector bytes one at a time */
            uc_decoder_t dec;
            uc_decoder_init(&dec);
            uc_frame_t fr;
            int got = 0;
            for (size_t k = 0; k < wl; k++)
                if (uc_decoder_feed(&dec, want[k], &fr)) got++;
            UT_CHECKF(got == 1 && fr.type == type && fr.len == len && memcmp(fr.payload, p, len) == 0,
                      "%s does not decode", name);
        }
        UT_CHECK(count >= 19);
    }

    int streams = uj_get(&d, 0, "streams");
    UT_CASE("R5.1 streams: garbage, wrong CRC and wrong length never hide good frames; sequence rules") {
        for (int it = uj_first(&d, streams); it >= 0; it = uj_next_item(&d, streams, it)) {
            static uint8_t bytes[1 << 15];
            size_t bl = unhex(&d, uj_get(&d, it, "hex"), bytes, sizeof bytes);
            uc_decoder_t dec;
            uc_decoder_init(&dec);
            uc_seq_track_t tr;
            memset(&tr, 0, sizeof tr);
            uc_frame_t fr;
            int expect = uj_get(&d, it, "expect"), idx = 0, ok = 1;
            for (size_t k = 0; k < bl; k++) {
                if (!uc_decoder_feed(&dec, bytes[k], &fr)) continue;
                do {
                    int e = uj_item(&d, expect, (uint32_t)idx++);
                    if (e < 0) {
                        ok = 0;
                        break;
                    }
                    uc_seq_result_t r = uc_seq_accept(&tr, fr.session, fr.seq);
                    const char *rs = r == UC_SEQ_NEW ? "new" : r == UC_SEQ_NEW_SESSION ? "new_session" : "old";
                    ok &= fr.type == field_u64(&d, e, "type") && fr.session == field_u64(&d, e, "session") &&
                          fr.seq == field_u64(&d, e, "seq") && uj_str_eq(&d, uj_get(&d, e, "seq_result"), rs);
                } while (uc_decoder_poll(&dec, &fr));
            }
            char name[64];
            uj_str(&d, uj_get(&d, it, "name"), name, sizeof name);
            UT_CHECKF(ok && (uint32_t)idx == d.tok[expect].size, "stream %s", name);
            UT_CHECKF(dec.crc_errors == field_u64(&d, it, "crc_errors"), "stream %s crc errors %u", name,
                      (unsigned)dec.crc_errors);
        }
    }

    UT_CASE("R5.1 1000 corrupted frames all rejected") {
        /* every single-bit flip of a good frame (and the vector's corrupted frames) */
        uint8_t good[UC_MAX_FRAME], p[8];
        uc_fan_cmd_t c = {3150, 2, UC_FCMD_ENABLE};
        uint8_t len = uc_pack_fan_cmd(p, &c);
        size_t gl = uc_encode_frame(good, UC_FAN_CMD, 0xDEADBEEFu, 42u, p, len);
        int rejected = 0, total = 0;
        unsigned rng = 12345;
        for (int k = 0; k < 1000; k++) {
            uint8_t f[UC_MAX_FRAME];
            memcpy(f, good, gl);
            rng = rng * 1103515245u + 12345u;
            size_t byte = 2 + (rng >> 8) % (gl - 2); /* never the start bytes: those are resynchronised */
            f[byte] ^= (uint8_t)(1u << ((rng >> 4) & 7));
            uc_decoder_t dec;
            uc_decoder_init(&dec);
            uc_frame_t fr;
            int got = 0;
            for (size_t q = 0; q < gl; q++) got += uc_decoder_feed(&dec, f[q], &fr);
            /* flush with zeros so a frame whose length grew is completed and checked */
            for (int q = 0; q < 300; q++) got += uc_decoder_feed(&dec, 0, &fr);
            total++;
            rejected += got == 0;
        }
        int corr = uj_get(&d, 0, "corrupted");
        for (int it = uj_first(&d, corr); it >= 0; it = uj_next_item(&d, corr, it)) {
            uint8_t f[600];
            size_t fl = unhex(&d, it, f, sizeof f);
            uc_decoder_t dec;
            uc_decoder_init(&dec);
            uc_frame_t fr;
            int got = 0;
            for (size_t q = 0; q < fl; q++) got += uc_decoder_feed(&dec, f[q], &fr);
            total++;
            rejected += got == 0;
        }
        UT_CHECKF(rejected == total, "%d of %d rejected", rejected, total);
        char v[96];
        snprintf(v, sizeof v, "%d of %d corrupted frames rejected", rejected, total);
        res_record("R5.1", "corrupted_frames_rejected", "every corrupted frame rejected", v, rejected == total,
                   "1000 single-bit flips of a fan_cmd frame plus the vector file's corrupted frames");
    }

    UT_CASE("contract: generated serial table matches the header's lengths") {
        static const struct {
            const char *name;
            unsigned len;
            unsigned type;
        } hdr[] = {{"height", UC_HEIGHT_LEN, UC_HEIGHT},          {"fan_cmd", UC_FAN_CMD_LEN, UC_FAN_CMD},
                   {"fan_config", UC_FAN_CONFIG_LEN, UC_FAN_CONFIG}, {"fan_state", UC_FAN_STATE_LEN, UC_FAN_STATE},
                   {"game_in", UC_GAME_IN_LEN, UC_GAME_IN},        {"game_out", UC_GAME_OUT_LEN, UC_GAME_OUT},
                   {"sim_ctrl", UC_SIM_CTRL_LEN, UC_SIM_CTRL}};
        for (unsigned k = 0; k < sizeof hdr / sizeof hdr[0]; k++) {
            int found = 0;
            for (int q = 0; q < uc_n_serial; q++) {
                if (strcmp(uc_serial[q].name, hdr[k].name)) continue;
                found = 1;
                unsigned sum = 0;
                for (int f = 0; f < uc_serial[q].n_fields; f++) {
                    const char *w = uc_serial[q].fields[f].wire;
                    sum += (unsigned)atoi(w + 1) / 8;
                }
                UT_CHECKF(uc_serial[q].len == hdr[k].len && sum == hdr[k].len && uc_serial[q].type == hdr[k].type,
                          "%s", hdr[k].name);
            }
            UT_CHECKF(found, "%s missing from contract.json", hdr[k].name);
        }
        UT_CHECK(strcmp(UC_CONTRACT_VERSION, uc_version) == 0);
    }
    free(text);
}

static uj_tok jt[1 << 16];

static void json_tests(const char *dir)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/json_vectors.json", dir);
    size_t n;
    char *text = slurp(path, &n);
    uj_doc d;
    UT_CASE("contract: json_vectors.json parses") { UT_CHECK(uj_parse(&d, text, n, jt, 1 << 16) == UJ_OK); }

    int good = uj_get(&d, 0, "good");
    UT_CASE("R5.1 good JSON messages are valid and encode to the same bytes") {
        for (int it = uj_first(&d, good); it >= 0; it = uj_next_item(&d, good, it)) {
            int msg = uj_get(&d, it, "msg");
            uc_problem p[4];
            int np = uc_validate(&d, msg, p, 4);
            UT_CHECKF(np == 0, "%s", np ? p[0].text : "");
            char out[UC_MAX_DATAGRAM + 1], want[UC_MAX_DATAGRAM + 1];
            uj_w w;
            uj_w_init(&w, out, sizeof out);
            uj_w_value(&w, &d, msg);
            int ol = uj_w_finish(&w);
            int wl = uj_str(&d, uj_get(&d, it, "json"), want, sizeof want);
            UT_CHECKF(ol == wl && memcmp(out, want, (size_t)ol) == 0, "\n      got  %s\n      want %s", out, want);
            /* and the canonical text decodes as a datagram */
            uj_tok t2[UC_MAX_TOKENS];
            uj_doc d2;
            char reason[200];
            UT_CHECKF(uc_decode(&d2, want, (size_t)wl, t2, UC_MAX_TOKENS, reason, sizeof reason), "%s", reason);
        }
    }
    int bad = uj_get(&d, 0, "bad");
    UT_CASE("R5.1 bad JSON messages are refused with the expected reason") {
        for (int it = uj_first(&d, bad); it >= 0; it = uj_next_item(&d, bad, it)) {
            uc_problem p[4];
            int np = uc_validate(&d, uj_get(&d, it, "msg"), p, 4);
            char want[200];
            uj_str(&d, uj_get(&d, it, "problem_starts_with"), want, sizeof want);
            UT_CHECKF(np > 0 && strncmp(p[0].text, want, strlen(want)) == 0, "want '%s', got '%s'", want,
                      np ? p[0].text : "(valid)");
        }
    }
    int mal = uj_get(&d, 0, "malformed_datagrams_hex");
    UT_CASE("R5.2 malformed datagrams are refused") {
        for (int it = uj_first(&d, mal); it >= 0; it = uj_next_item(&d, mal, it)) {
            uint8_t raw[4096];
            size_t rl = unhex(&d, it, raw, sizeof raw);
            uj_tok t2[UC_MAX_TOKENS];
            uj_doc d2;
            char reason[200];
            UT_CHECK(!uc_decode(&d2, (const char *)raw, rl, t2, UC_MAX_TOKENS, reason, sizeof reason));
        }
    }
    free(text);
}

static void json_unit_tests(void)
{
    UT_CASE("json: number text like Python repr") {
        static const struct {
            double v;
            const char *s;
        } cases[] = {{0.0, "0.0"},     {1.0, "1.0"},       {500.0, "500.0"},  {512.3, "512.3"},
                     {-12.5, "-12.5"}, {0.1, "0.1"},       {1e-05, "1e-05"},  {0.0001, "0.0001"},
                     {1e16, "1e+16"},  {1e15, "1000000000000000.0"},          {123456789.125, "123456789.125"},
                     {0.3, "0.3"},     {2.0 / 3.0, "0.6666666666666666"},     {1.4, "1.4"},
                     {-0.0, "-0.0"},   {5e-324, "5e-324"}, {1.7976931348623157e308, "1.7976931348623157e+308"}};
        for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) {
            char b[40];
            uj_fmt_double(b, cases[k].v);
            UT_CHECKF(strcmp(b, cases[k].s) == 0, "%s != %s", b, cases[k].s);
        }
        char b[32];
        uj_fmt_fixed(b, sizeof b, 3.14159, 2);
        UT_CHECK(strcmp(b, "3.14") == 0);
        uj_fmt_fixed(b, sizeof b, -0.004, 2);
        UT_CHECK(strcmp(b, "0.00") == 0);
    }
    UT_CASE("json: strings, escapes and UTF-8") {
        uj_tok t[16];
        uj_doc d;
        const char *s = "{\"a\":\"x\\u00e7\\n\",\"b\":\"\xc3\xa7\",\"a\":\"last\"}";
        UT_CHECK(uj_parse(&d, s, strlen(s), t, 16) == UJ_OK);
        UT_CHECK(uj_str_eq(&d, uj_get(&d, 0, "a"), "last")); /* last occurrence wins */
        char out[64];
        uj_w w;
        uj_w_init(&w, out, sizeof out);
        uj_w_value(&w, &d, 0);
        uj_w_finish(&w);
        UT_CHECKF(strcmp(out, "{\"a\":\"x\\u00e7\\n\",\"b\":\"\\u00e7\",\"a\":\"last\"}") == 0, "%s", out);
        UT_CHECK(uj_parse(&d, "\"\xff\"", 3, t, 16) == UJ_E_STRING);
        UT_CHECK(uj_parse(&d, "\"\xed\xa0\x80\"", 5, t, 16) == UJ_E_STRING); /* encoded surrogate */
        UT_CHECK(uj_parse(&d, "[1,]", 4, t, 16) == UJ_E_SYNTAX);
        UT_CHECK(uj_parse(&d, "01", 2, t, 16) == UJ_E_TRAILING);
        UT_CHECK(uj_parse(&d, "NaN", 3, t, 16) == UJ_E_NUMBER);
        UT_CHECK(uj_parse(&d, "[[[[[[[[[[[[[[[[[[[[1]]]]]]]]]]]]]]]]]]]", 41, t, 16) == UJ_E_TOKENS);
    }
}

static int count_problem;
static char last_problem[400];
static void collect(void *ctx, const char *p)
{
    (void)ctx;
    count_problem++;
    snprintf(last_problem, sizeof last_problem, "%s", p);
}

static void table_and_file_tests(const char *root)
{
    UT_CASE("contract: parameter table and checks") {
        for (int k = 0; k < uc_n_params; k++) {
            const uc_param *p = &uc_params[k];
            for (int q = k + 1; q < uc_n_params; q++) UT_CHECK(strcmp(p->name, uc_params[q].name) != 0);
            UT_CHECK(!strcmp(p->owner, "m2") || !strcmp(p->owner, "m3") || !strcmp(p->owner, "m4"));
            UT_CHECK(p->min <= p->def && p->def <= p->max);
            UT_CHECK(!strcmp(uc_check_parameter(p->name, 1, p->def), "ok"));
            UT_CHECK(!strcmp(uc_check_parameter(p->name, 1, p->max + 1), "out_of_range"));
            UT_CHECKF(p->help_what[0] && p->help_up[0] && p->help_down[0], "%s help", p->name);
        }
        UT_CHECK(!strcmp(uc_check_parameter("abs_max_rpm", 1, 1), "read_only"));
        UT_CHECK(!strcmp(uc_check_parameter("nope", 1, 1), "unknown_param"));
        UT_CHECK(!strcmp(uc_check_parameter("kp", 0, 0), "not_a_number"));
        UT_CHECK(!strcmp(uc_check_parameter("kp", 1, NAN), "not_a_number"));
        UT_CHECK(uc_n_params == 18);
    }

    UT_CASE("contract: M3 parameter ranges equal M3's own table (m3_cmd_check.c)") {
        char path[1024];
        snprintf(path, sizeof path, "%s/modules/m3-control-firmware/src/core/m3_core/m3_cmd_check.c", root);
        FILE *f = fopen(path, "rb");
        if (!f) {
            printf("    (M3 source not present, skipped)\n");
        } else {
            char line[512];
            int matched = 0, m3_params = 0;
            while (fgets(line, sizeof line, f)) {
                char name[64];
                double lo, hi;
                char *q = strstr(line, "{\"");
                if (!q || !strstr(line, "true}")) continue;
                if (sscanf(q, "{\"%63[A-Za-z0-9_]\", %lff, %lff", name, &lo, &hi) == 3) {
                    const uc_param *p = uc_param_by_name(name);
                    UT_CHECKF(p && !strcmp(p->owner, "m3") && p->min == lo && p->max == hi, "%s", name);
                    matched++;
                }
            }
            fclose(f);
            for (int k = 0; k < uc_n_params; k++) m3_params += !strcmp(uc_params[k].owner, "m3");
            UT_CHECKF(matched == m3_params, "%d of %d", matched, m3_params);
        }
    }

    UT_CASE("contract: session log file name is Windows-safe") {
        char name[64];
        UT_CHECK(uc_log_file_name("2026-12-04T14:30:05", name, sizeof name));
        UT_CHECK(!strcmp(name, "session_2026-12-04_14-30-05.jsonl"));
        UT_CHECK(!uc_log_file_name("a/b", name, sizeof name));
    }

    UT_CASE("contract: session log validator") {
        const char *header = "{\"log\":\"ultrasonik-session\",\"contract\":\"1.2.0\",\"started\":\"2026-12-04T14-30-05\"}";
        const char *msg = "{\"type\":\"model_height\",\"src\":\"m4\",\"session\":33,\"t\":123456,\"h_mm\":487.0,"
                          "\"valid\":true,\"reset\":false}";
        char good[512], back[512];
        snprintf(good, sizeof good, "{\"rx\":1.5,\"dir\":\"in\",\"peer\":\"m4\",\"msg\":%s}", msg);
        snprintf(back, sizeof back, "{\"rx\":1.0,\"dir\":\"in\",\"peer\":\"m4\",\"msg\":%s}", msg);
        uc_logcheck c;
        count_problem = 0;
        uc_logcheck_init(&c, 1, collect, NULL);
        uc_logcheck_line(&c, header, strlen(header));
        uc_logcheck_line(&c, good, strlen(good));
        UT_CHECK(c.problems == 0);
        uc_logcheck_line(&c, back, strlen(back));
        UT_CHECK(c.problems == 1 && strstr(last_problem, "backwards"));
        uc_logcheck_init(&c, 1, collect, NULL);
        uc_logcheck_line(&c, "{\"x\":1}", 7);
        UT_CHECK(c.problems == 1);
    }

    UT_CASE("contract: dataset validator") {
        char ok[512], bad[512];
        snprintf(ok, sizeof ok,
                 "%s\n0,speed_curve,1,1000,0,,980,300,0,2,,0\n10,speed_curve,1,1000,0,,990,300,0,2,512.5,1\n",
                 UC_DATASET_COLUMNS);
        UT_CHECK(uc_validate_dataset_text(ok, strlen(ok), NULL, NULL) == 0);
        UT_CHECK(uc_validate_dataset_text("a,b\n1,2\n", 8, NULL, NULL) > 0);
        snprintf(bad, sizeof bad, "%s\n10,s,1,1000,5,,980,300,0,2,,0\n0,s,1,1000,0,,980,300,0,2,,0\n",
                 UC_DATASET_COLUMNS);
        count_problem = 0;
        uc_validate_dataset_text(bad, strlen(bad), collect, NULL);
        UT_CHECK(count_problem >= 2);
    }

    UT_CASE("contract: model file validator") {
        const char *ok = "{\"model\":\"ultrasonik-plant\",\"version\":1,\"coefficients\":{\"tau_s\":0.12}}";
        UT_CHECK(uc_validate_model_text(ok, strlen(ok), NULL, NULL) == 0);
        UT_CHECK(uc_validate_model_text("{\"model\":\"x\"}", 13, NULL, NULL) > 0);
        const char *bad = "{\"model\":\"ultrasonik-plant\",\"version\":1,\"coefficients\":{\"a\":\"1\"}}";
        UT_CHECK(uc_validate_model_text(bad, strlen(bad), NULL, NULL) > 0);
    }
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "../test_vectors";
    const char *root = argc > 2 ? argv[2] : "../../..";
    serial_tests(dir);
    json_tests(dir);
    json_unit_tests();
    table_and_file_tests(root);
    int r = ut_summary("contract");
    char v[96];
    snprintf(v, sizeof v, "%d of %d cases, %d checks; CRC 0x29B1", ut_cases - ut_cases_failed, ut_cases, ut_checks);
    res_record("R5.1", "contract_c_vectors", "C encodes and decodes every vector message identically", v, r == 0,
               "frames, streams, sequence rules, JSON messages, parameter table, M3's range table, file formats");
    return r;
}
