/* JSON message validation against the generated contract tables; see uc_msg.h. */
#include "uc_msg.h"

#include "uc_tables.h"

#ifndef UJ_FREESTANDING
#include <string.h>
#else
static int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) a++, b++;
    return (unsigned char)*a - (unsigned char)*b;
}
#endif

/* ------------------------------------------------------------------ small text helpers */

typedef struct {
    char *b;
    size_t cap, n;
} sb;

static void sb_put(sb *s, const char *t)
{
    while (*t && s->n + 1 < s->cap) s->b[s->n++] = *t++;
    s->b[s->n] = '\0';
}

static void sb_putn(sb *s, const char *t, size_t n)
{
    for (size_t k = 0; k < n && s->n + 1 < s->cap; k++) s->b[s->n++] = t[k];
    s->b[s->n] = '\0';
}

static void sb_int(sb *s, long long v)
{
    char tmp[24];
    uj_fmt_i64(tmp, v);
    sb_put(s, tmp);
}

/* a spec limit as Python prints it (contract.json writes integral limits as integers) */
static void sb_limit(sb *s, double v)
{
    if (v == (double)(long long)v && v > -1e15 && v < 1e15) sb_int(s, (long long)v);
    else {
        char tmp[40];
        uj_fmt_double(tmp, v);
        sb_put(s, tmp);
    }
}

/* Python repr of a JSON value (strings in single quotes; enough for problem texts) */
static void sb_repr(sb *s, const uj_doc *d, int i)
{
    const uj_tok *t = &d->tok[i];
    switch (t->type) {
    case UJ_NULL: sb_put(s, "None"); break;
    case UJ_TRUE: sb_put(s, "True"); break;
    case UJ_FALSE: sb_put(s, "False"); break;
    case UJ_NUM:
        if (t->is_int) sb_putn(s, d->src + t->start, t->len);
        else {
            char tmp[40];
            uj_fmt_double(tmp, uj_num(d, i));
            sb_put(s, tmp);
        }
        break;
    case UJ_STR: {
        char tmp[UC_PROBLEM_LEN];
        if (uj_str(d, i, tmp, sizeof tmp) < 0) tmp[0] = '\0';
        sb_put(s, "'");
        sb_put(s, tmp);
        sb_put(s, "'");
        break;
    }
    default: {
        size_t n;
        const char *r = uj_raw(d, i, &n);
        sb_putn(s, r, n > 40 ? 40 : n);
    }
    }
}

static void sb_enum(sb *s, const uc_enum *e)
{
    sb_put(s, "[");
    for (int k = 0; k < e->n; k++) {
        if (k) sb_put(s, ", ");
        sb_put(s, "'");
        sb_put(s, e->values[k]);
        sb_put(s, "'");
    }
    sb_put(s, "]");
}

/* ------------------------------------------------------------------ field checks */

typedef struct {
    uc_problem *out;
    int cap, count;
} plist;

/* Returns 1 and fills msg when there is a problem. */
static int check_value(sb *msg, const char *name, const uc_field *f, const uj_doc *d, int v);

static int is_number_tok(const uj_doc *d, int v) { return d->tok[v].type == UJ_NUM; }

static int check_array(sb *msg, const char *name, const uc_field *f, const uj_doc *d, int v)
{
    uint32_t n = d->tok[v].size;
    if (n < f->min_items || n > f->max_items) {
        sb_put(msg, name);
        sb_put(msg, ": ");
        sb_int(msg, n);
        sb_put(msg, " items outside [");
        sb_int(msg, f->min_items);
        sb_put(msg, ", ");
        if (f->max_items >= 1073741824u) sb_put(msg, "None");
        else sb_int(msg, f->max_items);
        sb_put(msg, "]");
        return 1;
    }
    uint32_t idx = 0;
    for (int it = uj_first(d, v); it >= 0; it = uj_next_item(d, v, it), idx++) {
        char item_name[96];
        sb nm = {item_name, sizeof item_name, 0};
        sb_put(&nm, name);
        sb_put(&nm, "[");
        sb_int(&nm, idx);
        sb_put(&nm, "]");
        if (d->tok[it].type != UJ_OBJ) {
            sb_put(msg, item_name);
            sb_put(msg, ": object expected");
            return 1;
        }
        for (int q = 0; q < f->n_items; q++) {
            const uc_field *sub = &f->items[q];
            int sv = uj_get(d, it, sub->name);
            char sub_name[128];
            sb sn = {sub_name, sizeof sub_name, 0};
            sb_put(&sn, item_name);
            sb_put(&sn, ".");
            sb_put(&sn, sub->name);
            if (sv < 0) {
                if (sub->required) {
                    sb_put(msg, sub_name);
                    sb_put(msg, ": missing");
                    return 1;
                }
                continue;
            }
            if (check_value(msg, sub_name, sub, d, sv)) return 1;
        }
    }
    return 0;
}

static int check_value(sb *msg, const char *name, const uc_field *f, const uj_doc *d, int v)
{
    const uj_tok *t = &d->tok[v];
    if (t->type == UJ_NULL) {
        if (f->nullable) return 0;
        sb_put(msg, name);
        sb_put(msg, ": null not allowed");
        return 1;
    }
    const char *expect = 0;
    switch (f->type) {
    case UC_T_STRING:
        if (t->type != UJ_STR) {
            expect = "string expected";
            break;
        }
        if (f->enum_id >= 0 && uc_enum_index(f->enum_id, d, v) < 0) {
            sb_put(msg, name);
            sb_put(msg, ": ");
            sb_repr(msg, d, v);
            sb_put(msg, " not in ");
            sb_enum(msg, &uc_enums[f->enum_id]);
            return 1;
        }
        break;
    case UC_T_BOOL:
        if (t->type != UJ_TRUE && t->type != UJ_FALSE) expect = "bool expected";
        break;
    case UC_T_INT:
        if (t->type != UJ_NUM || !t->is_int) expect = "integer expected";
        break;
    case UC_T_U32:
        if (t->type != UJ_NUM || !t->is_int || t->len > 11 || uj_i64(d, v) < 0 || uj_i64(d, v) > 0xFFFFFFFFll)
            expect = "u32 expected";
        break;
    case UC_T_NUMBER:
        if (t->type != UJ_NUM) expect = "number expected";
        break;
    case UC_T_OBJECT:
        if (t->type != UJ_OBJ) expect = "object expected";
        break;
    case UC_T_ARRAY:
        if (t->type != UJ_ARR) {
            expect = "array expected";
            break;
        }
        if (check_array(msg, name, f, d, v)) return 1;
        break;
    }
    if (expect) {
        sb_put(msg, name);
        sb_put(msg, ": ");
        sb_put(msg, expect);
        return 1;
    }
    if (is_number_tok(d, v) && (f->has_min || f->has_max)) {
        double x = uj_num(d, v);
        if (f->has_min && x < f->min) {
            sb_put(msg, name);
            sb_put(msg, ": ");
            sb_repr(msg, d, v);
            sb_put(msg, " below ");
            sb_limit(msg, f->min);
            return 1;
        }
        if (f->has_max && x > f->max) {
            sb_put(msg, name);
            sb_put(msg, ": ");
            sb_repr(msg, d, v);
            sb_put(msg, " above ");
            sb_limit(msg, f->max);
            return 1;
        }
    }
    return 0;
}

static void add(plist *pl, const char *text)
{
    if (pl->out && pl->count < pl->cap) {
        size_t k = 0;
        for (; text[k] && k + 1 < UC_PROBLEM_LEN; k++) pl->out[pl->count].text[k] = text[k];
        pl->out[pl->count].text[k] = '\0';
    }
    pl->count++;
}

/* Checks the members of obj against a field table in one pass. */
static void check_fields(plist *pl, const uc_field *fields, int nf, const uj_doc *d, int obj, int report_missing)
{
    int where[32];
    for (int q = 0; q < nf && q < 32; q++) where[q] = -1;
    for (int k = uj_first(d, obj); k >= 0; k = uj_next_key(d, obj, k)) {
        const uj_tok *kt = &d->tok[k];
        for (int q = 0; q < nf && q < 32; q++) {
            if (fields[q].name_len != kt->len && !kt->has_esc) continue;
            if (uj_str_eq(d, k, fields[q].name)) {
                where[q] = k + 1; /* last occurrence wins */
                break;
            }
        }
    }
    for (int q = 0; q < nf && q < 32; q++) {
        char text[UC_PROBLEM_LEN];
        sb msg = {text, sizeof text, 0};
        text[0] = '\0';
        if (where[q] < 0) {
            if (report_missing || fields[q].required) {
                sb_put(&msg, fields[q].name);
                sb_put(&msg, ": missing");
                add(pl, text);
            }
            continue;
        }
        if (check_value(&msg, fields[q].name, &fields[q], d, where[q])) add(pl, text);
    }
}

int uc_validate_common(const uj_doc *d, int root, uc_problem *out, int cap)
{
    plist pl = {out, cap, 0};
    if (d->tok[root].type != UJ_OBJ) {
        add(&pl, "not_an_object");
        return pl.count;
    }
    check_fields(&pl, uc_common_fields, uc_n_common_fields, d, root, 1);
    return pl.count;
}

int uc_validate(const uj_doc *d, int root, uc_problem *out, int cap)
{
    int n = uc_validate_common(d, root, out, cap);
    if (n) return n;
    plist pl = {out, cap, 0};
    int ty = uj_get(d, root, "type");
    const uc_msgspec *m = uc_message_spec(d, ty);
    if (!m) {
        char text[UC_PROBLEM_LEN];
        sb msg = {text, sizeof text, 0};
        sb_put(&msg, "type: unknown message type ");
        sb_repr(&msg, d, ty);
        add(&pl, text);
        return pl.count;
    }
    check_fields(&pl, m->fields, m->n_fields, d, root, 0);
    if (strcmp(m->name, "command") == 0) {
        int cmd = uj_get(d, root, "cmd");
        if (uj_str_eq(d, cmd, "set") && (!uj_is_str(d, uj_get(d, root, "param")) || uj_get(d, root, "value") < 0))
            add(&pl, "set: param and value required");
        if (uj_str_eq(d, cmd, "mode") && !uj_is_str(d, uj_get(d, root, "mode"))) add(&pl, "mode: mode required");
    }
    return pl.count;
}

int uc_decode(uj_doc *d, const char *data, size_t n, uj_tok *toks, uint32_t cap, char *reason, size_t rcap)
{
    sb r = {reason, rcap, 0};
    if (rcap) reason[0] = '\0';
    if (n == 0 || n > UC_MAX_DATAGRAM) {
        sb_put(&r, "size");
        return 0;
    }
    uj_err e = uj_parse(d, data, n, toks, cap);
    if (e != UJ_OK) {
        sb_put(&r, "not json: ");
        sb_put(&r, uj_err_name(e));
        return 0;
    }
    uc_problem p[1];
    if (uc_validate_common(d, 0, p, 1)) {
        sb_put(&r, p[0].text);
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ lookups */

const uc_msgspec *uc_message_spec(const uj_doc *d, int type_tok)
{
    if (!uj_is_str(d, type_tok)) return 0;
    for (int k = 0; k < uc_n_messages; k++)
        if (uj_str_eq(d, type_tok, uc_messages[k].name)) return &uc_messages[k];
    return 0;
}

const uc_msgspec *uc_message_spec_by_name(const char *name)
{
    for (int k = 0; k < uc_n_messages; k++)
        if (strcmp(uc_messages[k].name, name) == 0) return &uc_messages[k];
    return 0;
}

int uc_param_index(const char *name)
{
    for (int k = 0; k < uc_n_params; k++)
        if (strcmp(uc_params[k].name, name) == 0) return k;
    return -1;
}

const uc_param *uc_param_by_name(const char *name)
{
    int k = uc_param_index(name);
    return k < 0 ? 0 : &uc_params[k];
}

const char *uc_check_parameter(const char *name, int is_number, double value)
{
    for (int k = 0; k < uc_n_rolimits; k++)
        if (strcmp(uc_rolimits[k].name, name) == 0) return "read_only";
    const uc_param *p = uc_param_by_name(name);
    if (!p) return "unknown_param";
    if (!is_number || value != value || value - value != 0.0) return "not_a_number";
    if (value < p->min || value > p->max) return "out_of_range";
    return "ok";
}

const uc_modemap *uc_mode(const char *mode)
{
    for (int k = 0; k < uc_n_modemaps; k++)
        if (strcmp(uc_modemaps[k].mode, mode) == 0) return &uc_modemaps[k];
    return 0;
}

const uc_command *uc_command_by_name(const char *name)
{
    for (int k = 0; k < uc_n_commands; k++)
        if (strcmp(uc_commands[k].name, name) == 0) return &uc_commands[k];
    return 0;
}

int uc_enum_index(int enum_id, const uj_doc *d, int str_tok)
{
    if (enum_id < 0 || enum_id >= uc_n_enums) return -1;
    const uc_enum *e = &uc_enums[enum_id];
    for (int k = 0; k < e->n; k++)
        if (uj_str_eq(d, str_tok, e->values[k])) return k;
    return -1;
}

const char *uc_enum_name(int enum_id, int value)
{
    if (enum_id < 0 || enum_id >= uc_n_enums || value < 0 || value >= uc_enums[enum_id].n) return "?";
    return uc_enums[enum_id].values[value];
}
