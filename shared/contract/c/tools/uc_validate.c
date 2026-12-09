/*
 * Validator for every module's tests:  uc_validate FILE [FILE ...]
 *
 *   .jsonl -> session log (or one JSON message per line if there is no session header)
 *   .csv   -> characterization dataset
 *   .json  -> model parameter file, or a single JSON message
 *   .bin   -> raw serial bytes (every frame must have a correct CRC and a known type)
 *
 * Exit code 0 when every file is valid. Files are read in blocks and checked line by line,
 * so a session log of any size is validated in constant memory.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uc_files.h"
#include "uc_json.h"
#include "uc_msg.h"
#include "uc_tables.h"
#include "ultrasonik_contract.h"

static int shown;

static void report(void *ctx, const char *problem)
{
    (void)ctx;
    if (shown++ < 50) printf("  - %s\n", problem);
}

static const char *ext(const char *path)
{
    const char *dot = strrchr(path, '.');
    return dot ? dot : "";
}

static int ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a;
        if (x != *b) return 0;
    }
    return *a == *b;
}

static char *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)(sz > 0 ? sz : 0) + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    *n = fread(buf, 1, (size_t)(sz > 0 ? sz : 0), f);
    buf[*n] = '\0';
    fclose(f);
    return buf;
}

/* .jsonl: streamed line by line */
static int check_jsonl(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        report(NULL, "cannot open file");
        return 1;
    }
    static char line[1 << 20];
    uc_logcheck lc;
    uc_logcheck_init(&lc, 1, report, NULL);
    int mode = -1; /* -1 undecided, 1 session log, 0 message per line */
    long ln = 0;
    int problems = 0;
    static uj_tok toks[4096];
    while (fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        ln++;
        if (mode < 0) {
            uj_doc d;
            size_t m = n;
            while (m && (line[m - 1] == '\n' || line[m - 1] == '\r')) m--;
            mode = uj_parse(&d, line, m, toks, 4096) == UJ_OK && d.tok[0].type == UJ_OBJ &&
                   uj_str_eq(&d, uj_get(&d, 0, "log"), UC_LOG_KIND);
        }
        if (mode == 1) {
            uc_logcheck_line(&lc, line, n);
            continue;
        }
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) n--;
        if (!n) continue;
        uj_doc d;
        if (uj_parse(&d, line, n, toks, 4096) != UJ_OK) {
            char b[64];
            snprintf(b, sizeof b, "line %ld: not json", ln);
            report(NULL, b);
            problems++;
            continue;
        }
        uc_problem p[8];
        int np = uc_validate(&d, 0, p, 8);
        for (int k = 0; k < np && k < 8; k++) {
            char b[300];
            snprintf(b, sizeof b, "line %ld: %s", ln, p[k].text);
            report(NULL, b);
        }
        problems += np;
    }
    fclose(f);
    return problems + lc.problems;
}

static int check_bin(const char *path)
{
    size_t n;
    char *data = slurp(path, &n);
    if (!data) {
        report(NULL, "cannot open file");
        return 1;
    }
    static uc_decoder_t dec;
    uc_decoder_init(&dec);
    uc_frame_t fr;
    int problems = 0;
    for (size_t i = 0; i < n; i++) {
        if (!uc_decoder_feed(&dec, (uint8_t)data[i], &fr)) continue;
        do {
            int k = 0;
            for (; k < uc_n_serial; k++)
                if (uc_serial[k].type == fr.type) break;
            char b[96];
            if (k == uc_n_serial) {
                snprintf(b, sizeof b, "unknown type 0x%02x", fr.type);
                report(NULL, b);
                problems++;
            } else if (fr.len != uc_serial[k].len) {
                snprintf(b, sizeof b, "%s: payload length %u != %u", uc_serial[k].name, fr.len, uc_serial[k].len);
                report(NULL, b);
                problems++;
            }
        } while (uc_decoder_poll(&dec, &fr));
    }
    if (dec.crc_errors) {
        char b[64];
        snprintf(b, sizeof b, "%lu frame(s) with a wrong CRC", (unsigned long)dec.crc_errors);
        report(NULL, b);
        problems++;
    }
    free(data);
    return problems;
}

static int check(const char *path)
{
    const char *e = ext(path);
    if (ieq(e, ".jsonl")) return check_jsonl(path);
    if (ieq(e, ".bin")) return check_bin(path);
    size_t n;
    char *text = slurp(path, &n);
    if (!text) {
        report(NULL, "cannot open file");
        return 1;
    }
    int problems;
    if (ieq(e, ".csv")) {
        problems = uc_validate_dataset_text(text, n, report, NULL);
    } else {
        static uj_tok toks[1 << 16];
        uj_doc d;
        if (uj_parse(&d, text, n, toks, 1 << 16) != UJ_OK) {
            report(NULL, "not json");
            problems = 1;
        } else if (d.tok[0].type == UJ_OBJ && uj_get(&d, 0, "model") >= 0) {
            problems = uc_validate_model_text(text, n, report, NULL);
        } else {
            uc_problem p[16];
            problems = uc_validate(&d, 0, p, 16);
            for (int k = 0; k < problems && k < 16; k++) report(NULL, p[k].text);
        }
    }
    free(text);
    return problems;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: uc_validate FILE [FILE ...]   (contract %s)\n"
               "  .jsonl session log or messages, .csv dataset, .json model or message, .bin serial bytes\n",
               UC_VERSION_STR);
        return 2;
    }
    int bad = 0;
    for (int i = 1; i < argc; i++) {
        shown = 0;
        printf("checking %s\n", argv[i]);
        int problems = check(argv[i]);
        printf("%s %s\n", problems ? "FAIL" : "OK  ", argv[i]);
        if (problems) bad++;
    }
    return bad ? 1 : 0;
}
