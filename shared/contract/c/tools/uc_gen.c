/*
 * Build-time generator: schemas/contract.json -> uc_tables.h + uc_tables.c
 *
 *     uc_gen <contract.json> <output directory>
 *
 * Run by CMake whenever contract.json changes, so the C tables can never drift from
 * the JSON contract. Output is deterministic (same input, same bytes).
 */
#include "uc_json.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_TOK 65536
static uj_tok toks[MAX_TOK];
static uj_doc D;
static FILE *H, *C;

static void die(const char *msg, const char *detail)
{
    fprintf(stderr, "uc_gen: %s %s\n", msg, detail ? detail : "");
    exit(1);
}

static int need(int obj, const char *key)
{
    int v = uj_get(&D, obj, key);
    if (v < 0) die("missing key", key);
    return v;
}

static const char *str(int i, char *buf, size_t cap)
{
    if (uj_str(&D, i, buf, cap) < 0) die("string expected", NULL);
    return buf;
}

/* C string literal */
static void cstr(FILE *f, int i)
{
    static char buf[8192];
    if (i < 0) {
        fputs("\"\"", f);
        return;
    }
    str(i, buf, sizeof buf);
    fputc('"', f);
    for (const unsigned char *p = (const unsigned char *)buf; *p; p++) {
        if (*p == '"' || *p == '\\') fprintf(f, "\\%c", *p);
        else if (*p == '\n') fputs("\\n", f);
        else if (*p < 0x20 || *p >= 0x7F) fprintf(f, "\\%03o", *p);
        else fputc(*p, f);
    }
    fputc('"', f);
}

static void ident(char *out, const char *a, const char *b)
{
    size_t n = 0;
    for (const char *p = a; *p; p++) out[n++] = isalnum((unsigned char)*p) ? (char)toupper((unsigned char)*p) : '_';
    if (b) {
        out[n++] = '_';
        for (const char *p = b; *p; p++) out[n++] = isalnum((unsigned char)*p) ? (char)toupper((unsigned char)*p) : '_';
    }
    out[n] = '\0';
}

static double num(int i)
{
    if (!uj_is_num(&D, i)) die("number expected", NULL);
    return uj_num(&D, i);
}

/* ---- enums: named ones first, then inline lists found in field specs ---- */
#define MAX_ENUMS 64
static char enum_names[MAX_ENUMS][200];
static int enum_tok[MAX_ENUMS];
static int n_enums;

static int enum_index_by_name(const char *name)
{
    for (int k = 0; k < n_enums; k++)
        if (strcmp(enum_names[k], name) == 0) return k;
    return -1;
}

static int add_inline_enum(int arr, const char *owner)
{
    for (int k = 0; k < n_enums; k++)
        if (enum_tok[k] == arr) return k;
    if (n_enums >= MAX_ENUMS) die("too many enums", NULL);
    snprintf(enum_names[n_enums], sizeof enum_names[0], "_%s", owner);
    enum_tok[n_enums] = arr;
    return n_enums++;
}

static int field_enum(int spec, const char *owner)
{
    int e = uj_get(&D, spec, "enum");
    if (e < 0) return -1;
    if (uj_is_str(&D, e)) {
        char name[64];
        str(e, name, sizeof name);
        int k = enum_index_by_name(name);
        if (k < 0) die("unknown enum", name);
        return k;
    }
    return add_inline_enum(e, owner);
}

static int ftype(int spec)
{
    static const char *const names[] = {"string", "bool", "int", "u32", "number", "object", "array"};
    for (int k = 0; k < 7; k++)
        if (uj_str_eq(&D, need(spec, "type"), names[k])) return k;
    die("unknown field type", NULL);
    return 0;
}

static int arrays_written;

/* Writes the field array for an object of field specs; returns its C name in out. */
static void write_fields(int obj, const char *cname, const char *owner, int exported)
{
    /* nested item arrays first */
    char sub[64][96];
    int ns = 0;
    for (int k = uj_first(&D, obj); k >= 0; k = uj_next_key(&D, obj, k)) {
        int s = k + 1;
        int items = uj_get(&D, s, "items");
        sub[ns][0] = '\0';
        if (items >= 0) {
            char fname[64];
            str(k, fname, sizeof fname);
            snprintf(sub[ns], sizeof sub[0], "%s_%s", cname, fname);
            char own[128];
            snprintf(own, sizeof own, "%s_%s", owner, fname);
            write_fields(items, sub[ns], own, 0);
        }
        ns++;
    }
    fprintf(C, "%sconst uc_field %s[] = {\n", exported ? "" : "static ", cname);
    ns = 0;
    for (int k = uj_first(&D, obj); k >= 0; k = uj_next_key(&D, obj, k)) {
        int s = k + 1;
        char fname[64], own[160];
        str(k, fname, sizeof fname);
        snprintf(own, sizeof own, "%s_%s", owner, fname);
        int mn = uj_get(&D, s, "min"), mx = uj_get(&D, s, "max");
        int r = uj_get(&D, s, "required"), nl = uj_get(&D, s, "nullable");
        int mi = uj_get(&D, s, "min_items"), ma = uj_get(&D, s, "max_items");
        fprintf(C, "    {\"%s\", %u, %d, %d, %d, %d, %d, %d, %.17g, %.17g, %lu, %lu, %s, %d},\n", fname,
                (unsigned)strlen(fname), ftype(s), uj_bool(&D, r), uj_bool(&D, nl), mn >= 0, mx >= 0,
                field_enum(s, own), mn >= 0 ? num(mn) : 0.0, mx >= 0 ? num(mx) : 0.0,
                mi >= 0 ? (unsigned long)uj_i64(&D, mi) : 0ul, ma >= 0 ? (unsigned long)uj_i64(&D, ma) : 1073741824ul,
                sub[ns][0] ? sub[ns] : "0",
                sub[ns][0] ? (int)D.tok[uj_get(&D, s, "items")].size : 0);
        ns++;
    }
    fprintf(C, "};\n\n");
    arrays_written++;
}

int main(int argc, char **argv)
{
    if (argc != 3) die("usage: uc_gen <contract.json> <outdir>", NULL);
    FILE *in = fopen(argv[1], "rb");
    if (!in) die("cannot open", argv[1]);
    static char text[1 << 21];
    size_t n = fread(text, 1, sizeof text - 1, in);
    fclose(in);
    uj_err e = uj_parse(&D, text, n, toks, MAX_TOK);
    if (e != UJ_OK) die("contract.json is not valid JSON:", uj_err_name(e));
    char path[1024], buf[512], id[256];

    snprintf(path, sizeof path, "%s/uc_tables.h", argv[2]);
    H = fopen(path, "wb");
    snprintf(path, sizeof path, "%s/uc_tables.c", argv[2]);
    C = fopen(path, "wb");
    if (!H || !C) die("cannot write to", argv[2]);

    fprintf(H, "/* Generated by uc_gen from schemas/contract.json. Do not edit. */\n"
               "#ifndef UC_TABLES_H\n#define UC_TABLES_H\n#include \"uc_spec.h\"\n\n");
    fprintf(C, "/* Generated by uc_gen from schemas/contract.json. Do not edit. */\n#include \"uc_tables.h\"\n\n");

    str(need(0, "version"), buf, sizeof buf);
    fprintf(H, "#define UC_VERSION_STR \"%s\"\n\n", buf);
    fprintf(C, "const char uc_version[] = \"%s\";\n\n", buf);

    int ports = need(0, "ports");
    for (int k = uj_first(&D, ports); k >= 0; k = uj_next_key(&D, ports, k)) {
        ident(id, str(k, buf, sizeof buf), NULL);
        fprintf(H, "#define UC_PORT_%s %lld\n", id, (long long)uj_i64(&D, k + 1));
    }
    int tmo = need(0, "timeouts_ms");
    for (int k = uj_first(&D, tmo); k >= 0; k = uj_next_key(&D, tmo, k)) {
        ident(id, str(k, buf, sizeof buf), NULL);
        fprintf(H, "#define UC_TMO_%s_MS %lld\n", id, (long long)uj_i64(&D, k + 1));
    }
    fputc('\n', H);

    /* named enums */
    int enums = need(0, "enums");
    for (int k = uj_first(&D, enums); k >= 0; k = uj_next_key(&D, enums, k)) {
        str(k, enum_names[n_enums], sizeof enum_names[0]);
        enum_tok[n_enums++] = k + 1;
    }

    /* JSON message specs (this also collects inline enums) */
    int json = need(0, "json");
    write_fields(need(json, "common"), "uc_common_fields", "common", 1);
    int msgs = need(json, "messages");
    for (int k = uj_first(&D, msgs); k >= 0; k = uj_next_key(&D, msgs, k)) {
        char cname[600];
        snprintf(cname, sizeof cname, "f_%s", str(k, buf, sizeof buf));
        write_fields(need(k + 1, "fields"), cname, buf, 0);
    }

    /* enum tables */
    for (int q = 0; q < n_enums; q++) {
        int arr = enum_tok[q];
        fprintf(C, "static const char *const e_%d[] = {", q);
        int idx = 0;
        for (int it = uj_first(&D, arr); it >= 0; it = uj_next_item(&D, arr, it), idx++) {
            cstr(C, it);
            fputs(", ", C);
            if (enum_names[q][0] != '_') {
                char v[64];
                ident(id, enum_names[q], str(it, v, sizeof v));
                fprintf(H, "#define UC_%s %d\n", id, idx);
            }
        }
        fprintf(C, "0};\n");
        if (enum_names[q][0] != '_') {
            ident(id, enum_names[q], NULL);
            fprintf(H, "#define UC_ENUM_%s %d\n", id, q);
        }
    }
    fprintf(C, "const uc_enum uc_enums[] = {\n");
    for (int q = 0; q < n_enums; q++)
        fprintf(C, "    {\"%s\", e_%d, %u},\n", enum_names[q], q, (unsigned)D.tok[enum_tok[q]].size);
    fprintf(C, "};\nconst int uc_n_enums = %d;\n\n", n_enums);

    fprintf(C, "const int uc_n_common_fields = %u;\n\n", (unsigned)D.tok[need(json, "common")].size);

    fprintf(C, "const uc_msgspec uc_messages[] = {\n");
    int mi = 0;
    for (int k = uj_first(&D, msgs); k >= 0; k = uj_next_key(&D, msgs, k), mi++) {
        int m = k + 1, from = uj_get(&D, m, "from");
        str(k, buf, sizeof buf);
        fprintf(C, "    {\"%s\", ", buf);
        if (from >= 0 && uj_is_str(&D, from)) cstr(C, from);
        else fputs("\"\"", C);
        fprintf(C, ", f_%s, %u},\n", buf, (unsigned)D.tok[need(m, "fields")].size);
        ident(id, buf, NULL);
        fprintf(H, "#define UC_MSG_%s %d\n", id, mi);
    }
    fprintf(C, "};\nconst int uc_n_messages = %d;\n\n", mi);

    /* parameters */
    int params = need(0, "parameters");
    fprintf(C, "const uc_param uc_params[] = {\n");
    int pi = 0;
    for (int it = uj_first(&D, params); it >= 0; it = uj_next_item(&D, params, it), pi++) {
        int help = need(it, "help"), disp = uj_get(&D, it, "display");
        fputs("    {", C);
        cstr(C, need(it, "name")); fputs(", ", C);
        cstr(C, need(it, "owner")); fputs(", ", C);
        cstr(C, uj_get(&D, it, "unit")); fputs(", ", C);
        cstr(C, uj_get(&D, it, "label")); fputs(", ", C);
        cstr(C, need(help, "what")); fputs(", ", C);
        cstr(C, need(help, "up")); fputs(", ", C);
        cstr(C, need(help, "down")); fputs(", ", C);
        cstr(C, disp >= 0 ? uj_get(&D, disp, "unit") : -1);
        fprintf(C, ", %.17g, %.17g, %.17g, %.17g, %.17g},\n", disp >= 0 ? num(need(disp, "scale")) : 1.0,
                num(need(it, "min")), num(need(it, "max")), num(need(it, "step")), num(need(it, "default")));
        ident(id, str(need(it, "name"), buf, sizeof buf), NULL);
        fprintf(H, "#define UC_PARAM_%s %d\n", id, pi);
    }
    fprintf(C, "};\nconst int uc_n_params = %d;\n\n", pi);
    fprintf(H, "#define UC_N_PARAMS %d\n", pi);

    int ro = need(0, "read_only_limits");
    fprintf(C, "const uc_rolimit uc_rolimits[] = {\n");
    int ri = 0;
    for (int it = uj_first(&D, ro); it >= 0; it = uj_next_item(&D, ro, it), ri++) {
        fputs("    {", C);
        cstr(C, need(it, "name")); fputs(", ", C);
        cstr(C, need(it, "owner"));
        fprintf(C, ", %.17g},\n", num(need(it, "value")));
    }
    fprintf(C, "};\nconst int uc_n_rolimits = %d;\n\n", ri);

    /* commands and the mode map */
    int cmds = need(0, "commands");
    fprintf(C, "const uc_command uc_commands[] = {\n");
    int ci = 0, modemap = -1;
    for (int k = uj_first(&D, cmds); k >= 0; k = uj_next_key(&D, cmds, k), ci++) {
        int own = need(k + 1, "owner"), mask = 0;
        if (uj_is_str(&D, own)) {
            mask = 1 << (str(own, buf, sizeof buf)[1] - '0');
        } else {
            for (int it = uj_first(&D, own); it >= 0; it = uj_next_item(&D, own, it)) {
                str(it, buf, sizeof buf);
                mask |= 1 << (buf[1] - '0');
            }
        }
        if (uj_get(&D, k + 1, "map") >= 0) modemap = uj_get(&D, k + 1, "map");
        str(k, buf, sizeof buf);
        fprintf(C, "    {\"%s\", %d},\n", buf, mask);
    }
    fprintf(C, "};\nconst int uc_n_commands = %d;\n\n", ci);
    fprintf(C, "const uc_modemap uc_modemaps[] = {\n");
    int mmi = 0;
    if (modemap >= 0) {
        for (int k = uj_first(&D, modemap); k >= 0; k = uj_next_key(&D, modemap, k), mmi++) {
            int m3 = uj_get(&D, k + 1, "m3"), m4 = uj_get(&D, k + 1, "m4");
            fprintf(C, "    {\"%s\", ", str(k, buf, sizeof buf));
            if (m3 >= 0) cstr(C, m3); else fputs("0", C);
            fputs(", ", C);
            if (m4 >= 0) cstr(C, m4); else fputs("0", C);
            fputs("},\n", C);
        }
    }
    fprintf(C, "};\nconst int uc_n_modemaps = %d;\n\n", mmi);

    /* serial messages (layout check against the hand-written header) */
    int ser = need(need(0, "serial"), "messages");
    int si = 0;
    for (int k = uj_first(&D, ser); k >= 0; k = uj_next_key(&D, ser, k), si++) {
        int f = need(k + 1, "fields");
        fprintf(C, "static const uc_sfield s_%d[] = {\n", si);
        for (int it = uj_first(&D, f); it >= 0; it = uj_next_item(&D, f, it)) {
            fputs("    {", C);
            cstr(C, need(it, "name")); fputs(", ", C);
            cstr(C, need(it, "wire")); fputs("},\n", C);
        }
        fprintf(C, "};\n");
    }
    fprintf(C, "const uc_smsg uc_serial[] = {\n");
    si = 0;
    for (int k = uj_first(&D, ser); k >= 0; k = uj_next_key(&D, ser, k), si++) {
        int m = k + 1;
        fprintf(C, "    {\"%s\", %lld, %lld, s_%d, %u},\n", str(k, buf, sizeof buf), (long long)uj_i64(&D, need(m, "type")),
                (long long)uj_i64(&D, need(m, "len")), si, (unsigned)D.tok[need(m, "fields")].size);
    }
    fprintf(C, "};\nconst int uc_n_serial = %d;\n", si);

    fprintf(H, "\n#endif\n");
    fclose(H);
    fclose(C);
    (void)arrays_written;
    return 0;
}
