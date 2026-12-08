/*
 * Generates test_vectors/vectors.json and test_vectors/json_vectors.json.
 *
 *   uc_make_vectors <test_vectors dir> [repo root]
 *
 * Run only when the contract changes; the output is committed and every implementation's
 * tests read it. The three frames M3 has used since its first tests are included with M3's
 * own session, sequence and field values, and their bytes are checked against M3's fixture
 * (modules/m3-control-firmware/fixtures/contract_test_vectors.json) when it is present.
 * Every corrupted frame is checked to be rejected before it is written.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uc_json.h"
#include "uc_msg.h"
#include "uc_tables.h"
#include "ultrasonik_contract.h"

/* ---------------------------------------------------------------- frames */

typedef struct {
    const char *name;
    uint32_t session, seq;
    const char *fields; /* "key=value,..." in layout order */
} fvec;

static const fvec FRAMES[] = {
    /* identical to modules/m3-control-firmware/fixtures/contract_test_vectors.json */
    {"height", 287454020u, 7, "raw_mm=512,filt_mm=505,vel_mm_s=-120,flags=3,frame_no=1234,capture_us=9876543210,fps_x10=601"},
    {"fan_cmd", 3735928559u, 42, "bottom_rpm=3150,top_level=2,flags=1"},
    {"fan_state", 16909060u, 99, "bottom_rpm=3001,bottom_power_pm=512,top_power_pm=0,state=1,fault_code=0,echo_seq=41"},
    /* every other message and the edges of each field */
    {"height", 1, 0, "raw_mm=-32768,filt_mm=32767,vel_mm_s=0,flags=4,frame_no=4294967295,capture_us=18446744073709551615,fps_x10=0"},
    {"height", 0xFFFFFFFFu, 0xFFFFFFFFu, "raw_mm=0,filt_mm=0,vel_mm_s=-1,flags=0,frame_no=0,capture_us=0,fps_x10=1200"},
    {"fan_cmd", 5, 1, "bottom_rpm=0,top_level=0,flags=2"},
    {"fan_cmd", 5, 2, "bottom_rpm=6000,top_level=3,flags=3"},
    {"fan_config", 77, 3, "kp_x1000=1500,ki_x1000=250,rate_rpm_s=8000,power_limit_pm=900"},
    {"fan_config", 77, 4, "kp_x1000=65535,ki_x1000=0,rate_rpm_s=65535,power_limit_pm=0"},
    {"fan_state", 9, 1000, "bottom_rpm=65535,bottom_power_pm=1000,top_power_pm=700,state=4,fault_code=4,echo_seq=4294967295"},
    /* 1.2.0: M1-local items and the new fault code */
    {"fan_cmd", 6, 1, "bottom_rpm=450,top_level=0,flags=5"},
    {"fan_state", 9, 1001, "bottom_rpm=0,bottom_power_pm=0,top_power_pm=0,state=3,fault_code=7,echo_seq=12"},
    {"sim_ctrl", 0x51A, 0, "flags=1"},
    {"sim_ctrl", 0x51A, 1, "flags=15"},
    {"game_in", 0x12345678u, 10, "ball_mm=450,range_lo_mm=100,range_hi_mm=850,game_enabled=1,obstacle_speed=3"},
    {"game_in", 0x12345678u, 11, "ball_mm=-32768,range_lo_mm=-5,range_hi_mm=32767,game_enabled=0,obstacle_speed=10"},
    {"game_out", 0xCAFEBABEu, 20, "zone=5,in_zone=1,phase=2,score=65535,knob_pm=1000"},
    {"game_out", 0xCAFEBABEu, 21, "zone=0,in_zone=0,phase=0,score=0,knob_pm=0"},
    {"game_out", 0xCAFEBABEu, 22, "zone=3,in_zone=0,phase=3,score=12,knob_pm=487"},
};
#define NFRAMES (int)(sizeof FRAMES / sizeof FRAMES[0])

/* payload from the field list, using the contract's wire types (little-endian) */
static int payload(const fvec *v, uint8_t *p, uint8_t *type)
{
    const uc_smsg *m = NULL;
    for (int k = 0; k < uc_n_serial; k++)
        if (!strcmp(uc_serial[k].name, v->name)) m = &uc_serial[k];
    if (!m) return -1;
    *type = m->type;
    const char *s = v->fields;
    int n = 0;
    for (int f = 0; f < m->n_fields; f++) {
        const char *eq = strchr(s, '=');
        if (!eq || strncmp(s, m->fields[f].name, (size_t)(eq - s)) != 0) return -1;
        char *end;
        unsigned long long u = strtoull(eq + 1, &end, 10);
        if (eq[1] == '-') u = (unsigned long long)strtoll(eq + 1, &end, 10);
        int bytes = atoi(m->fields[f].wire + 1) / 8;
        for (int b = 0; b < bytes; b++) p[n++] = (uint8_t)(u >> (8 * b));
        s = *end == ',' ? end + 1 : end;
    }
    return n == m->len ? n : -1;
}

static size_t frame_bytes(const fvec *v, uint8_t *out)
{
    uint8_t p[UC_MAX_PAYLOAD], type;
    int n = payload(v, p, &type);
    if (n < 0) {
        fprintf(stderr, "bad vector %s\n", v->name);
        exit(1);
    }
    return uc_encode_frame(out, type, v->session, v->seq, p, (uint8_t)n);
}

static void hex(FILE *f, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) fprintf(f, "%02x", b[i]);
}

/* ---------------------------------------------------------------- streams */

static size_t fan(uint8_t *out, uint32_t session, uint32_t seq)
{
    uc_fan_cmd_t c = {3000, 0, 1};
    uint8_t p[8];
    return uc_encode_frame(out, UC_FAN_CMD, session, seq, p, uc_pack_fan_cmd(p, &c));
}

typedef struct {
    uint32_t session, seq;
    const char *result;
} expect;

static void stream(FILE *f, int *first, const char *name, const uint8_t *data, size_t n, const expect *e, int ne,
                   int crc_errors)
{
    fprintf(f, "%s  {\"name\": \"%s\", \"hex\": \"", *first ? "" : ",\n", name);
    *first = 0;
    hex(f, data, n);
    fprintf(f, "\", \"expect\": [");
    for (int k = 0; k < ne; k++)
        fprintf(f, "%s{\"type\": %d, \"session\": %u, \"seq\": %u, \"seq_result\": \"%s\"}", k ? ", " : "", UC_FAN_CMD,
                e[k].session, e[k].seq, e[k].result);
    fprintf(f, "], \"crc_errors\": %d}", crc_errors);
}

static void streams(FILE *f)
{
    uint8_t g1[64], g2[64], g3[64], rs[64], rs1[64], buf[2048];
    size_t l1 = fan(g1, 100, 1), l2 = fan(g2, 100, 2), l3 = fan(g3, 100, 3), lr = fan(rs, 555, 0), lr1 = fan(rs1, 555, 1);
    uint8_t bad_crc[64], bad_len[64];
    memcpy(bad_crc, g2, l2);
    bad_crc[l2 - 1] ^= 0xFF;
    memcpy(bad_len, g2, l2);
    bad_len[3] = 200; /* length byte corrupted: must not swallow the next good frame */
    int first = 1;
    size_t n;
#define CAT(src, len) (memcpy(buf + n, src, len), n += (len))
    n = 0; CAT(g1, l1); CAT(g2, l2); CAT(g3, l3);
    { expect e[] = {{100, 1, "new_session"}, {100, 2, "new"}, {100, 3, "new"}}; stream(f, &first, "three_good", buf, n, e, 3, 0); }
    /* a false start (A5 5A 01 A5 ...) claims 165 payload bytes; once they have arrived its CRC
     * fails and the search resumes inside it, so g2 is still found */
    n = 0; CAT("\x00\xA5\x13", 3); CAT(g1, l1); CAT("\xA5\xA5\x5A\x01", 4); CAT(g2, l2); memset(buf + n, 0, 200); n += 200;
    { expect e[] = {{100, 1, "new_session"}, {100, 2, "new"}}; stream(f, &first, "garbage_between", buf, n, e, 2, 1); }
    n = 0; CAT(g1, l1); CAT(bad_crc, l2); CAT(g3, l3);
    { expect e[] = {{100, 1, "new_session"}, {100, 3, "new"}}; stream(f, &first, "bad_crc_dropped", buf, n, e, 2, 1); }
    n = 0; CAT(g1, l1); CAT(bad_len, l2); CAT(g3, l3); memset(buf + n, 0, 255); n += 255;
    { expect e[] = {{100, 1, "new_session"}, {100, 3, "new"}}; stream(f, &first, "bad_length_resync", buf, n, e, 2, 1); }
    n = 0; CAT(g1, l1); CAT(g2, l2); CAT(g2, l2); CAT(g1, l1); CAT(g3, l3);
    { expect e[] = {{100, 1, "new_session"}, {100, 2, "new"}, {100, 2, "old"}, {100, 1, "old"}, {100, 3, "new"}};
      stream(f, &first, "duplicate_ignored", buf, n, e, 5, 0); }
    n = 0; CAT(g1, l1); CAT(g2, l2); CAT(rs, lr); CAT(rs1, lr1);
    { expect e[] = {{100, 1, "new_session"}, {100, 2, "new"}, {555, 0, "new_session"}, {555, 1, "new"}};
      stream(f, &first, "session_restart_from_zero", buf, n, e, 4, 0); }
    n = 0; CAT(g2, l2); CAT(rs, lr); CAT(g3, l3);
    { expect e[] = {{100, 2, "new_session"}, {555, 0, "new_session"}, {100, 3, "new_session"}};
      stream(f, &first, "old_session_after_restart_is_new_session", buf, n, e, 3, 0); }
    n = 0; CAT(g1, l1); CAT("\xA5", 1);
    { expect e[] = {{100, 1, "new_session"}}; stream(f, &first, "trailing_start_byte", buf, n, e, 1, 0); }
#undef CAT
}

/* ---------------------------------------------------------------- corrupted */

static uint64_t rng = 396;
static uint32_t rnd(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t)(rng >> 16);
}

/* valid frames with 1 to 3 flipped bits after the start bytes; CRC-16/CCITT has Hamming distance 4
 * at these lengths, so every one of them must be rejected */
static void corrupted(FILE *f, int count)
{
    for (int k = 0; k < count; k++) {
        uint8_t fr[UC_MAX_FRAME];
        size_t n = frame_bytes(&FRAMES[rnd() % NFRAMES], fr);
        int nb = 1 + (int)(rnd() % 3);
        size_t used[3];
        for (int b = 0; b < nb; b++) {
            size_t bit;
            int again;
            do {
                bit = 16 + rnd() % (uint32_t)(n * 8 - 16);
                again = 0;
                for (int q = 0; q < b; q++) again |= used[q] == bit;
            } while (again);
            used[b] = bit;
            fr[bit / 8] ^= (uint8_t)(1u << (bit % 8));
        }
        uc_decoder_t d;
        uc_decoder_init(&d);
        uc_frame_t out;
        for (size_t i = 0; i < n; i++)
            if (uc_decoder_feed(&d, fr[i], &out)) {
                fprintf(stderr, "a corrupted frame passed the CRC\n");
                exit(1);
            }
        fprintf(f, "%s  \"", k ? ",\n" : "");
        hex(f, fr, n);
        fputc('"', f);
    }
}

/* ---------------------------------------------------------------- JSON vectors */

static const char *const GOOD[] = {
    "{\"type\":\"height\",\"src\":\"m2\",\"session\":11,\"t\":123456,\"raw_mm\":512.3,\"raw_valid\":true,\"filt_mm\":510.9,\"vel_mm_s\":-12.5,\"filt_valid\":true,\"bridged\":false,\"frame\":1234,\"capture_us\":9876543210,\"fps\":60.2}",
    "{\"type\":\"height\",\"src\":\"m2\",\"session\":11,\"t\":123456,\"raw_mm\":null,\"raw_valid\":false,\"filt_mm\":null,\"vel_mm_s\":null,\"filt_valid\":false,\"bridged\":false,\"frame\":1235,\"capture_us\":9876559877,\"fps\":54.0}",
    "{\"type\":\"status\",\"src\":\"m3\",\"session\":22,\"t\":123456,\"state\":\"run\",\"fault\":\"none\",\"mode\":\"hold\",\"target_valid\":true,\"target_mm\":500.0,\"h_used_mm\":498.2,\"n_wanted_rpm\":3120,\"rpm\":3105,\"bottom_power_pm\":520,\"top_power_pm\":0,\"top_level\":0,\"m1_state\":2,\"m1_fault_code\":0,\"game_phase\":0,\"game_score\":0,\"ball_stuck\":false,\"diag\":{\"commands\":3}}",
    "{\"type\":\"status\",\"src\":\"m3\",\"session\":22,\"t\":123457,\"state\":\"run\",\"fault\":\"none\",\"mode\":\"game\",\"rpm\":2100,\"bottom_power_pm\":330,\"top_power_pm\":0,\"m1_state\":2,\"m1_fault_code\":0,\"game_phase\":2,\"game_score\":4,\"game_zone\":3,\"game_in_zone\":true}",
    "{\"type\":\"target_points\",\"src\":\"m4\",\"session\":33,\"t\":123456,\"points\":[{\"t\":1400,\"h\":500,\"ff\":0,\"top\":0},{\"t\":1433,\"h\":502.5,\"ff\":12.0,\"top\":1}]}",
    "{\"type\":\"model_height\",\"src\":\"m4\",\"session\":33,\"t\":123456,\"h_mm\":487.0,\"valid\":true,\"reset\":false}",
    "{\"type\":\"command\",\"src\":\"m5\",\"session\":44,\"t\":123456,\"request_id\":7,\"cmd\":\"set\",\"param\":\"kp\",\"value\":1.4}",
    "{\"type\":\"command\",\"src\":\"m5\",\"session\":44,\"t\":123456,\"request_id\":8,\"cmd\":\"mode\",\"mode\":\"wave\"}",
    "{\"type\":\"command\",\"src\":\"m5\",\"session\":44,\"t\":123456,\"request_id\":9,\"cmd\":\"start\"}",
    "{\"type\":\"ack\",\"src\":\"m3\",\"session\":22,\"t\":123456,\"request_id\":7,\"cmd\":\"set\",\"ok\":true,\"pending\":false,\"param\":\"kp\",\"applied\":1.4,\"reason\":\"ok\"}",
    "{\"type\":\"ack\",\"src\":\"m3\",\"session\":22,\"t\":123456,\"request_id\":10,\"cmd\":\"set\",\"ok\":false,\"pending\":false,\"param\":\"kp\",\"applied\":1.2,\"reason\":\"out_of_range\"}",
    "{\"type\":\"marker\",\"src\":\"m5\",\"session\":44,\"t\":123456,\"request_id\":7,\"label\":\"kp 1.2 -> 1.4\",\"param\":\"kp\",\"value\":1.4,\"module\":\"m3\"}",
    "{\"type\":\"health\",\"src\":\"m5\",\"session\":44,\"t\":123456,\"modules\":{\"m2\":{\"online\":true,\"age_ms\":16}}}",
};

static const struct {
    const char *msg, *problem;
} BAD[] = {
    {"{\"src\":\"m2\",\"session\":1,\"t\":1}", "type: missing"},
    {"{\"type\":\"height\",\"src\":\"m9\",\"session\":1,\"t\":1}", "src:"},
    {"{\"type\":\"height\",\"src\":\"m2\",\"session\":-1,\"t\":1}", "session: u32 expected"},
    {"{\"type\":\"height\",\"src\":\"m2\",\"session\":1,\"t\":1.5}", "t: integer expected"},
    {"{\"type\":\"status\",\"src\":\"m3\",\"session\":1,\"t\":1,\"state\":\"flying\",\"fault\":\"none\",\"mode\":\"hold\",\"rpm\":0,\"bottom_power_pm\":0,\"top_power_pm\":0}", "state:"},
    {"{\"type\":\"status\",\"src\":\"m3\",\"session\":1,\"t\":1,\"state\":\"run\",\"fault\":\"none\",\"mode\":\"game\",\"rpm\":0,\"bottom_power_pm\":0,\"top_power_pm\":0,\"game_zone\":6}", "game_zone: 6 above 5"},
    {"{\"type\":\"status\",\"src\":\"m3\",\"session\":1,\"t\":1,\"state\":\"fault\",\"fault\":\"m1_fault\",\"mode\":\"hold\",\"rpm\":0,\"bottom_power_pm\":0,\"top_power_pm\":0,\"m1_fault_code\":8}", "m1_fault_code: 8 above 7"},
    {"{\"type\":\"target_points\",\"src\":\"m4\",\"session\":1,\"t\":1,\"points\":[]}", "points:"},
    {"{\"type\":\"target_points\",\"src\":\"m4\",\"session\":1,\"t\":1,\"points\":[{\"t\":1}]}", "points[0].h: missing"},
    {"{\"type\":\"command\",\"src\":\"m5\",\"session\":1,\"t\":1,\"request_id\":1,\"cmd\":\"launch\"}", "cmd:"},
    {"{\"type\":\"command\",\"src\":\"m5\",\"session\":1,\"t\":1,\"request_id\":1,\"cmd\":\"set\"}", "set:"},
    {"{\"type\":\"ack\",\"src\":\"m3\",\"session\":1,\"t\":1,\"request_id\":1,\"cmd\":\"set\",\"ok\":\"yes\",\"reason\":\"ok\"}", "ok: bool expected"},
    {"{\"type\":\"unknown_kind\",\"src\":\"m3\",\"session\":1,\"t\":1}", "type: unknown"},
};

static void json_str(FILE *f, const char *s)
{
    char buf[4096];
    uj_w w;
    uj_w_init(&w, buf, sizeof buf);
    uj_w_str(&w, s);
    uj_w_finish(&w);
    fputs(buf, f);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: uc_make_vectors <test_vectors dir> [repo root]\n");
        return 2;
    }
    char path[1200];
    /* M3's fixture: the first three frames must be byte-identical */
    if (argc > 2) {
        snprintf(path, sizeof path, "%s/modules/m3-control-firmware/fixtures/contract_test_vectors.json", argv[2]);
        FILE *m3 = fopen(path, "rb");
        if (m3) {
            static char text[1 << 20];
            size_t n = fread(text, 1, sizeof text - 1, m3);
            fclose(m3);
            static uj_tok t[1 << 15];
            uj_doc d;
            if (uj_parse(&d, text, n, t, 1 << 15) == UJ_OK) {
                int fr = uj_get(&d, 0, "frames"), k = 0;
                for (int it = uj_first(&d, fr); it >= 0 && k < 3; it = uj_next_item(&d, fr, it), k++) {
                    char want[600], got[600];
                    uj_str(&d, uj_get(&d, it, "hex"), want, sizeof want);
                    uint8_t b[UC_MAX_FRAME];
                    size_t bl = frame_bytes(&FRAMES[k], b);
                    for (size_t i = 0; i < bl; i++) snprintf(got + 2 * i, 3, "%02x", b[i]);
                    if (strcmp(want, got) != 0) {
                        fprintf(stderr, "layout differs from M3 for frame %d\n", k);
                        return 1;
                    }
                }
            }
        }
    }
    snprintf(path, sizeof path, "%s/vectors.json", argv[1]);
    FILE *f = fopen(path, "wb");
    if (!f) return 1;
    fprintf(f, "{\n \"_note\": \"Generated by shared/contract/c/tools/uc_make_vectors.c; do not edit by hand.\",\n");
    fprintf(f, " \"contract\": \"%s\",\n \"crc_check\": {\"ascii\": \"123456789\", \"crc\": %u},\n \"frames\": [\n",
            UC_VERSION_STR, (unsigned)uc_crc16((const uint8_t *)"123456789", 9));
    for (int k = 0; k < NFRAMES; k++) {
        uint8_t b[UC_MAX_FRAME];
        size_t n = frame_bytes(&FRAMES[k], b);
        uint8_t type;
        uint8_t p[UC_MAX_PAYLOAD];
        payload(&FRAMES[k], p, &type);
        fprintf(f, "%s  {\"name\": \"%s\", \"type\": %u, \"session\": %u, \"seq\": %u, \"fields\": {", k ? ",\n" : "",
                FRAMES[k].name, type, FRAMES[k].session, FRAMES[k].seq);
        const char *s = FRAMES[k].fields;
        int first = 1;
        while (*s) {
            const char *eq = strchr(s, '='), *e = strchr(s, ',');
            if (!e) e = s + strlen(s);
            fprintf(f, "%s\"%.*s\": %.*s", first ? "" : ", ", (int)(eq - s), s, (int)(e - eq - 1), eq + 1);
            first = 0;
            s = *e ? e + 1 : e;
        }
        fprintf(f, "}, \"hex\": \"");
        hex(f, b, n);
        fprintf(f, "\"}");
    }
    fprintf(f, "\n ],\n \"streams\": [\n");
    streams(f);
    fprintf(f, "\n ],\n \"corrupted\": [\n");
    corrupted(f, 1000);
    fprintf(f, "\n ]\n}\n");
    fclose(f);

    snprintf(path, sizeof path, "%s/json_vectors.json", argv[1]);
    f = fopen(path, "wb");
    if (!f) return 1;
    fprintf(f, "{\n \"_note\": \"Generated by shared/contract/c/tools/uc_make_vectors.c; do not edit by hand.\",\n");
    fprintf(f, " \"contract\": \"%s\",\n \"good\": [\n", UC_VERSION_STR);
    int ng = (int)(sizeof GOOD / sizeof GOOD[0]), nb = (int)(sizeof BAD / sizeof BAD[0]);
    for (int k = 0; k < ng; k++) {
        /* each good message must be valid and already canonical */
        static uj_tok t[1024];
        uj_doc d;
        uc_problem pr[2];
        if (uj_parse(&d, GOOD[k], strlen(GOOD[k]), t, 1024) != UJ_OK || uc_validate(&d, 0, pr, 2)) {
            fprintf(stderr, "good vector %d is not valid\n", k);
            return 1;
        }
        fprintf(f, "%s  {\"msg\": %s, \"json\": ", k ? ",\n" : "", GOOD[k]);
        json_str(f, GOOD[k]);
        fputc('}', f);
    }
    fprintf(f, "\n ],\n \"bad\": [\n");
    for (int k = 0; k < nb; k++) {
        fprintf(f, "%s  {\"msg\": %s, \"problem_starts_with\": ", k ? ",\n" : "", BAD[k].msg);
        json_str(f, BAD[k].problem);
        fputc('}', f);
    }
    fprintf(f, "\n ],\n \"malformed_datagrams_hex\": [\"\", \"7b\", \"5b5d\", \"6e756c6c\", \"fffe\", "
               "\"7b2274797065223a317d\", \"");
    const char *nan = "{\"type\":\"height\",\"src\":\"m2\",\"session\":1,\"t\":NaN}";
    hex(f, (const uint8_t *)nan, strlen(nan));
    fprintf(f, "\", \"");
    for (int k = 0; k < 1500; k++) fputs("78", f);
    fprintf(f, "\"]\n}\n");
    fclose(f);
    printf("wrote %d frames, 8 streams, 1000 corrupted, %d+%d JSON vectors\n", NFRAMES, ng, nb);
    return 0;
}
