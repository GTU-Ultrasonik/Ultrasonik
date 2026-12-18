/* JSON reader and writer; see uc_json.h. */
#include "uc_json.h"

#ifndef UJ_FREESTANDING
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define uj_memcpy memcpy
#define uj_strlen strlen
#else
static void *uj_memcpy(void *d, const void *s, size_t n)
{
    unsigned char *dd = (unsigned char *)d;
    const unsigned char *ss = (const unsigned char *)s;
    while (n--) *dd++ = *ss++;
    return d;
}
static size_t uj_strlen(const char *s)
{
    size_t n = 0;
    while (s[n]) n++;
    return n;
}
#endif

/* ===================================================================== reader */

typedef struct {
    const unsigned char *s;
    size_t n, i;
    uj_tok *tok;
    uint32_t used, cap;
    int depth;
} uj_p;

static void ws(uj_p *p)
{
    while (p->i < p->n) {
        unsigned char c = p->s[p->i];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') break;
        p->i++;
    }
}

static int hex4(const unsigned char *s, unsigned *out)
{
    unsigned v = 0;
    for (int k = 0; k < 4; k++) {
        unsigned c = s[k], d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return 0;
        v = (v << 4) | d;
    }
    *out = v;
    return 1;
}

/* Length of the valid UTF-8 sequence starting at s (1..4), 0 if invalid. Same rules as
 * Python's strict decoder: no overlong forms, no encoded surrogates, <= U+10FFFF. */
static int utf8_len(const unsigned char *s, size_t avail)
{
    unsigned c = s[0];
    if (c < 0x80) return 1;
    if (c < 0xC2) return 0;
    if (c < 0xE0) {
        if (avail < 2 || (s[1] & 0xC0) != 0x80) return 0;
        return 2;
    }
    if (c < 0xF0) {
        if (avail < 3 || (s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80) return 0;
        if (c == 0xE0 && s[1] < 0xA0) return 0; /* overlong */
        if (c == 0xED && s[1] >= 0xA0) return 0; /* surrogate */
        return 3;
    }
    if (c < 0xF5) {
        if (avail < 4 || (s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80 || (s[3] & 0xC0) != 0x80) return 0;
        if (c == 0xF0 && s[1] < 0x90) return 0;
        if (c == 0xF4 && s[1] >= 0x90) return 0;
        return 4;
    }
    return 0;
}

static uj_err parse_string(uj_p *p, uj_tok *t)
{
    p->i++; /* opening quote */
    t->start = (uint32_t)p->i;
    t->has_esc = 0;
    while (p->i < p->n) {
        unsigned char c = p->s[p->i];
        if (c == '"') {
            t->len = (uint32_t)(p->i - t->start);
            p->i++;
            return UJ_OK;
        }
        if (c < 0x20) return UJ_E_STRING;
        if (c == '\\') {
            t->has_esc = 1;
            if (p->i + 1 >= p->n) return UJ_E_STRING;
            unsigned char e = p->s[p->i + 1];
            if (e == 'u') {
                unsigned u;
                if (p->i + 6 > p->n || !hex4(p->s + p->i + 2, &u)) return UJ_E_STRING;
                p->i += 6;
            } else if (e == '"' || e == '\\' || e == '/' || e == 'b' || e == 'f' || e == 'n' || e == 'r' ||
                       e == 't') {
                p->i += 2;
            } else {
                return UJ_E_STRING;
            }
            continue;
        }
        if (c < 0x80) {
            p->i++;
        } else {
            int k = utf8_len(p->s + p->i, p->n - p->i);
            if (!k) return UJ_E_STRING;
            p->i += (size_t)k;
        }
    }
    return UJ_E_STRING;
}

static uj_err parse_number(uj_p *p, uj_tok *t)
{
    size_t i = p->i;
    const unsigned char *s = p->s;
    int is_int = 1;
    t->start = (uint32_t)i;
    if (i < p->n && s[i] == '-') i++;
    if (i >= p->n) return UJ_E_NUMBER;
    if (s[i] == '0') {
        i++;
    } else if (s[i] >= '1' && s[i] <= '9') {
        while (i < p->n && s[i] >= '0' && s[i] <= '9') i++;
    } else {
        return UJ_E_NUMBER;
    }
    if (i < p->n && s[i] == '.') {
        is_int = 0;
        i++;
        if (i >= p->n || s[i] < '0' || s[i] > '9') return UJ_E_NUMBER;
        while (i < p->n && s[i] >= '0' && s[i] <= '9') i++;
    }
    if (i < p->n && (s[i] == 'e' || s[i] == 'E')) {
        is_int = 0;
        i++;
        if (i < p->n && (s[i] == '+' || s[i] == '-')) i++;
        if (i >= p->n || s[i] < '0' || s[i] > '9') return UJ_E_NUMBER;
        while (i < p->n && s[i] >= '0' && s[i] <= '9') i++;
    }
    t->len = (uint32_t)(i - p->i);
    t->is_int = (uint8_t)is_int;
    p->i = i;
    return UJ_OK;
}

static int lit(uj_p *p, const char *w, size_t n)
{
    if (p->n - p->i < n) return 0;
    for (size_t k = 0; k < n; k++)
        if (p->s[p->i + k] != (unsigned char)w[k]) return 0;
    p->i += n;
    return 1;
}

static uj_err parse_value(uj_p *p);

static uj_err parse_container(uj_p *p, uint32_t me, int is_obj)
{
    uj_tok *t = &p->tok[me];
    char close = is_obj ? '}' : ']';
    if (++p->depth > UJ_MAX_DEPTH) return UJ_E_DEPTH;
    p->i++;
    ws(p);
    if (p->i < p->n && p->s[p->i] == (unsigned char)close) {
        p->i++;
        p->depth--;
        t->next = p->used;
        return UJ_OK;
    }
    for (;;) {
        uj_err e;
        if (is_obj) {
            if (p->i >= p->n || p->s[p->i] != '"') return UJ_E_SYNTAX;
            if (p->used >= p->cap) return UJ_E_TOKENS;
            uj_tok *k = &p->tok[p->used++];
            k->type = UJ_STR;
            k->is_int = 0;
            k->size = 0;
            if ((e = parse_string(p, k)) != UJ_OK) return e;
            k->next = p->used;
            ws(p);
            if (p->i >= p->n || p->s[p->i] != ':') return UJ_E_SYNTAX;
            p->i++;
            ws(p);
        }
        if ((e = parse_value(p)) != UJ_OK) return e;
        p->tok[me].size++;
        ws(p);
        if (p->i >= p->n) return UJ_E_SYNTAX;
        if (p->s[p->i] == ',') {
            p->i++;
            ws(p);
            continue;
        }
        if (p->s[p->i] == (unsigned char)close) {
            p->i++;
            break;
        }
        return UJ_E_SYNTAX;
    }
    p->depth--;
    p->tok[me].next = p->used;
    return UJ_OK;
}

static uj_err parse_value(uj_p *p)
{
    if (p->i >= p->n) return UJ_E_SYNTAX;
    if (p->used >= p->cap) return UJ_E_TOKENS;
    uint32_t me = p->used++;
    uj_tok *t = &p->tok[me];
    t->is_int = 0;
    t->has_esc = 0;
    t->size = 0;
    t->start = (uint32_t)p->i;
    t->len = 0;
    unsigned char c = p->s[p->i];
    uj_err e = UJ_OK;
    switch (c) {
    case '{':
        t->type = UJ_OBJ;
        e = parse_container(p, me, 1);
        p->tok[me].len = (uint32_t)(p->i - p->tok[me].start);
        return e;
    case '[':
        t->type = UJ_ARR;
        e = parse_container(p, me, 0);
        p->tok[me].len = (uint32_t)(p->i - p->tok[me].start);
        return e;
    case '"':
        t->type = UJ_STR;
        e = parse_string(p, t);
        break;
    case 't':
        t->type = UJ_TRUE;
        if (!lit(p, "true", 4)) return UJ_E_SYNTAX;
        t->len = 4;
        break;
    case 'f':
        t->type = UJ_FALSE;
        if (!lit(p, "false", 5)) return UJ_E_SYNTAX;
        t->len = 5;
        break;
    case 'n':
        t->type = UJ_NULL;
        if (!lit(p, "null", 4)) return UJ_E_SYNTAX;
        t->len = 4;
        break;
    default:
        if (c == '-' || (c >= '0' && c <= '9')) {
            t->type = UJ_NUM;
            e = parse_number(p, t);
        } else if (c == 'N' || c == 'I') {
            return UJ_E_NUMBER; /* NaN, Infinity: valid for Python's default parser, rejected by the contract */
        } else {
            return UJ_E_SYNTAX;
        }
    }
    p->tok[me].next = p->used;
    return e;
}

uj_err uj_parse(uj_doc *doc, const char *src, size_t len, uj_tok *toks, uint32_t cap)
{
    uj_p p;
    p.s = (const unsigned char *)src;
    p.n = len;
    p.i = 0;
    p.tok = toks;
    p.used = 0;
    p.cap = cap;
    p.depth = 0;
    doc->src = src;
    doc->src_len = len;
    doc->tok = toks;
    doc->n = 0;
    doc->cap = cap;
    ws(&p);
    if (p.i >= p.n) return UJ_E_EMPTY;
    uj_err e = parse_value(&p);
    if (e != UJ_OK) return e;
    ws(&p);
    if (p.i != p.n) return UJ_E_TRAILING;
    doc->n = p.used;
    return UJ_OK;
}

const char *uj_err_name(uj_err e)
{
    static const char *const names[] = {"ok", "empty", "syntax", "string", "number", "depth", "tokens", "trailing"};
    return (unsigned)e < sizeof names / sizeof names[0] ? names[e] : "?";
}

/* ===================================================================== navigation */

int uj_first(const uj_doc *d, int c)
{
    if (c < 0 || (uint32_t)c >= d->n) return -1;
    const uj_tok *t = &d->tok[c];
    if ((t->type != UJ_OBJ && t->type != UJ_ARR) || t->size == 0) return -1;
    return c + 1;
}

int uj_next_key(const uj_doc *d, int obj, int key)
{
    /* key token, then its value subtree */
    uint32_t after = d->tok[key + 1].next;
    return after < d->tok[obj].next ? (int)after : -1;
}

int uj_next_item(const uj_doc *d, int arr, int item)
{
    uint32_t after = d->tok[item].next;
    return after < d->tok[arr].next ? (int)after : -1;
}

int uj_get(const uj_doc *d, int obj, const char *key)
{
    if (obj < 0 || (uint32_t)obj >= d->n || d->tok[obj].type != UJ_OBJ) return -1;
    int found = -1;
    for (int k = uj_first(d, obj); k >= 0; k = uj_next_key(d, obj, k))
        if (uj_str_eq(d, k, key)) found = k + 1;
    return found;
}

int uj_item(const uj_doc *d, int arr, uint32_t i)
{
    if (arr < 0 || (uint32_t)arr >= d->n || d->tok[arr].type != UJ_ARR || i >= d->tok[arr].size) return -1;
    int it = uj_first(d, arr);
    while (i-- && it >= 0) it = uj_next_item(d, arr, it);
    return it;
}

int uj_is_num(const uj_doc *d, int i) { return i >= 0 && (uint32_t)i < d->n && d->tok[i].type == UJ_NUM; }
int uj_is_str(const uj_doc *d, int i) { return i >= 0 && (uint32_t)i < d->n && d->tok[i].type == UJ_STR; }
int uj_is_bool(const uj_doc *d, int i)
{
    return i >= 0 && (uint32_t)i < d->n && (d->tok[i].type == UJ_TRUE || d->tok[i].type == UJ_FALSE);
}
int uj_bool(const uj_doc *d, int i) { return i >= 0 && (uint32_t)i < d->n && d->tok[i].type == UJ_TRUE; }

const char *uj_raw(const uj_doc *d, int i, size_t *len)
{
    const uj_tok *t = &d->tok[i];
    if (t->type == UJ_STR) {
        *len = t->len + 2;
        return d->src + t->start - 1;
    }
    *len = t->len;
    return d->src + t->start;
}

double uj_num(const uj_doc *d, int i)
{
    if (!uj_is_num(d, i)) return 0.0;
    double v = 0.0;
    uj_parse_double(d->src + d->tok[i].start, d->tok[i].len, &v);
    return v;
}

int64_t uj_i64(const uj_doc *d, int i)
{
    if (!uj_is_num(d, i) || !d->tok[i].is_int) return 0;
    const char *s = d->src + d->tok[i].start;
    uint32_t n = d->tok[i].len, k = 0;
    int neg = 0;
    if (s[0] == '-') {
        neg = 1;
        k = 1;
    }
    uint64_t v = 0;
    for (; k < n; k++) {
        unsigned dgt = (unsigned)(s[k] - '0');
        if (v > (UINT64_MAX - dgt) / 10) return neg ? INT64_MIN : INT64_MAX;
        v = v * 10 + dgt;
    }
    if (neg) return v > (uint64_t)INT64_MAX + 1 ? INT64_MIN : (int64_t)(0 - v);
    return v > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)v;
}

/* Decodes the next code point of a string body; returns bytes consumed (0 at end). */
static size_t next_cp(const char *s, size_t n, size_t i, uint32_t *cp)
{
    if (i >= n) return 0;
    unsigned char c = (unsigned char)s[i];
    if (c == '\\') {
        char e = s[i + 1];
        switch (e) {
        case 'b': *cp = '\b'; return 2;
        case 'f': *cp = '\f'; return 2;
        case 'n': *cp = '\n'; return 2;
        case 'r': *cp = '\r'; return 2;
        case 't': *cp = '\t'; return 2;
        case 'u': {
            unsigned u = 0;
            hex4((const unsigned char *)s + i + 2, &u);
            if (u >= 0xD800 && u < 0xDC00 && i + 12 <= n && s[i + 6] == '\\' && s[i + 7] == 'u') {
                unsigned lo;
                if (hex4((const unsigned char *)s + i + 8, &lo) && lo >= 0xDC00 && lo < 0xE000) {
                    *cp = 0x10000u + ((u - 0xD800u) << 10) + (lo - 0xDC00u);
                    return 12;
                }
            }
            *cp = u; /* a lone surrogate stays as it is, like Python */
            return 6;
        }
        default: *cp = (unsigned char)e; return 2;
        }
    }
    if (c < 0x80) {
        *cp = c;
        return 1;
    }
    int k = utf8_len((const unsigned char *)s + i, n - i);
    if (k == 2) *cp = ((c & 0x1Fu) << 6) | ((unsigned char)s[i + 1] & 0x3Fu);
    else if (k == 3) *cp = ((c & 0x0Fu) << 12) | (((unsigned char)s[i + 1] & 0x3Fu) << 6) | ((unsigned char)s[i + 2] & 0x3Fu);
    else *cp = ((c & 0x07u) << 18) | (((unsigned char)s[i + 1] & 0x3Fu) << 12) |
               (((unsigned char)s[i + 2] & 0x3Fu) << 6) | ((unsigned char)s[i + 3] & 0x3Fu);
    return (size_t)(k ? k : 1);
}

static size_t put_utf8(char *out, uint32_t cp)
{
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18)); out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

int uj_str_eq(const uj_doc *d, int i, const char *s)
{
    if (!uj_is_str(d, i)) return 0;
    const uj_tok *t = &d->tok[i];
    const char *b = d->src + t->start;
    if (!t->has_esc) {
        uint32_t k = 0;
        for (; k < t->len; k++)
            if (s[k] == '\0' || s[k] != b[k]) return 0;
        return s[k] == '\0';
    }
    char tmp[4];
    size_t pos = 0, j = 0;
    uint32_t cp;
    size_t used;
    while ((used = next_cp(b, t->len, pos, &cp)) != 0) {
        size_t m = put_utf8(tmp, cp);
        for (size_t q = 0; q < m; q++, j++)
            if (s[j] != tmp[q]) return 0;
        pos += used;
    }
    return s[j] == '\0';
}

int uj_str(const uj_doc *d, int i, char *buf, size_t cap)
{
    if (!uj_is_str(d, i) || cap == 0) return -1;
    const uj_tok *t = &d->tok[i];
    const char *b = d->src + t->start;
    size_t pos = 0, j = 0, used;
    uint32_t cp;
    while ((used = next_cp(b, t->len, pos, &cp)) != 0) {
        char tmp[4];
        size_t m = put_utf8(tmp, cp);
        if (j + m >= cap) return -1;
        for (size_t q = 0; q < m; q++) buf[j++] = tmp[q];
        pos += used;
    }
    buf[j] = '\0';
    return (int)j;
}

/* ===================================================================== numbers */

static const double POW10[] = {1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
                               1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};

#ifdef UJ_FREESTANDING
static double pow10i(int e)
{
    double r = 1.0;
    int neg = e < 0;
    if (neg) e = -e;
    while (e > 22) {
        r *= 1e22;
        e -= 22;
    }
    r *= POW10[e];
    return neg ? 1.0 / r : r;
}
#endif

int uj_parse_double(const char *s, size_t n, double *out)
{
    if (n == 0 || n > 400) return 0;
#ifndef UJ_FREESTANDING
    char tmp[401];
    uj_memcpy(tmp, s, n);
    tmp[n] = '\0';
    char *end;
    *out = strtod(tmp, &end); /* correctly rounded; the C locale is never changed by these programs */
    return end == tmp + n;
#else
    /* Clinger's fast path is exact for up to 15 significant digits and |exponent| <= 22,
     * which covers everything the dashboard receives; larger values are close (<= 1 ulp off). */
    size_t i = 0;
    int neg = 0, exp10 = 0, digits = 0;
    uint64_t m = 0;
    if (s[i] == '-') { neg = 1; i++; }
    for (; i < n && s[i] >= '0' && s[i] <= '9'; i++) {
        if (digits < 19) { m = m * 10 + (uint64_t)(s[i] - '0'); if (m) digits++; }
        else exp10++;
    }
    if (i < n && s[i] == '.') {
        for (i++; i < n && s[i] >= '0' && s[i] <= '9'; i++) {
            if (digits < 19) { m = m * 10 + (uint64_t)(s[i] - '0'); if (m) digits++; exp10--; }
        }
    }
    if (i < n && (s[i] == 'e' || s[i] == 'E')) {
        int eneg = 0, ev = 0;
        i++;
        if (i < n && (s[i] == '+' || s[i] == '-')) { eneg = s[i] == '-'; i++; }
        for (; i < n && s[i] >= '0' && s[i] <= '9'; i++) if (ev < 10000) ev = ev * 10 + (s[i] - '0');
        exp10 += eneg ? -ev : ev;
    }
    if (i != n) return 0;
    double v = (double)m;
    if (exp10 < 0 && exp10 >= -22) v /= POW10[-exp10];
    else if (exp10 != 0) v *= pow10i(exp10);
    *out = neg ? -v : v;
    return 1;
#endif
}

int uj_fmt_u64(char *buf, uint64_t v)
{
    char tmp[21];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    for (int k = 0; k < n; k++) buf[k] = tmp[n - 1 - k];
    buf[n] = '\0';
    return n;
}

int uj_fmt_i64(char *buf, int64_t v)
{
    if (v < 0) {
        buf[0] = '-';
        return 1 + uj_fmt_u64(buf + 1, (uint64_t)0 - (uint64_t)v);
    }
    return uj_fmt_u64(buf, (uint64_t)v);
}

static int is_finite(double v) { return v == v && v - v == 0.0; }

/* Shortest significant digits (and decimal exponent) that read back as v (v > 0). */
static int shortest_digits(double v, char *digits, int *exp10)
{
#ifndef UJ_FREESTANDING
    char tmp[40];
    for (int prec = 0; prec < 17; prec++) {
        snprintf(tmp, sizeof tmp, "%.*e", prec, v);
        if (strtod(tmp, NULL) == v) break;
    }
    /* tmp = d.ddddde[+-]xx */
    int nd = 0;
    char *p = tmp;
    for (; *p && *p != 'e'; p++)
        if (*p >= '0' && *p <= '9') digits[nd++] = *p;
    *exp10 = atoi(p + 1);
    while (nd > 1 && digits[nd - 1] == '0') nd--;
    digits[nd] = '\0';
    return nd;
#else
    int e = 0;
    double x = v;
    while (x >= 10.0) { x /= 10.0; e++; }
    while (x < 1.0) { x *= 10.0; e--; }
    for (int prec = 1; prec <= 17; prec++) {
        double scale = pow10i(prec - 1 - e);
        double r = v * scale;
        uint64_t q = (uint64_t)(r + 0.5);
        double back = (double)q / scale;
        if (back == v || prec == 17) {
            char tmp[21];
            int nd = uj_fmt_u64(tmp, q);
            if (nd > prec) e++; /* rounding carried to a new digit */
            while (nd > 1 && tmp[nd - 1] == '0') nd--;
            for (int k = 0; k < nd; k++) digits[k] = tmp[k];
            digits[nd] = '\0';
            *exp10 = e;
            return nd;
        }
    }
    digits[0] = '0';
    digits[1] = '\0';
    *exp10 = 0;
    return 1;
#endif
}

int uj_fmt_double(char *buf, double v)
{
    if (!is_finite(v)) {
        buf[0] = 'n'; buf[1] = 'u'; buf[2] = 'l'; buf[3] = 'l'; buf[4] = '\0';
        return 4;
    }
    int n = 0;
    if (v < 0 || (v == 0 && 1.0 / v < 0)) {
        buf[n++] = '-';
        v = -v;
    }
    if (v == 0) {
        buf[n++] = '0'; buf[n++] = '.'; buf[n++] = '0';
        buf[n] = '\0';
        return n;
    }
    char dg[24];
    int e;
    int nd = shortest_digits(v, dg, &e);
    if (e >= -4 && e < 16) { /* Python repr: fixed notation in this range */
        if (e >= 0) {
            for (int k = 0; k <= e; k++) buf[n++] = k < nd ? dg[k] : '0';
            buf[n++] = '.';
            if (nd > e + 1)
                for (int k = e + 1; k < nd; k++) buf[n++] = dg[k];
            else
                buf[n++] = '0';
        } else {
            buf[n++] = '0';
            buf[n++] = '.';
            for (int k = -1; k > e; k--) buf[n++] = '0';
            for (int k = 0; k < nd; k++) buf[n++] = dg[k];
        }
    } else {
        buf[n++] = dg[0];
        if (nd > 1) {
            buf[n++] = '.';
            for (int k = 1; k < nd; k++) buf[n++] = dg[k];
        }
        buf[n++] = 'e';
        buf[n++] = e < 0 ? '-' : '+';
        int ae = e < 0 ? -e : e;
        if (ae < 10) buf[n++] = '0';
        n += uj_fmt_u64(buf + n, (uint64_t)ae);
    }
    buf[n] = '\0';
    return n;
}

int uj_fmt_fixed(char *buf, size_t cap, double v, int decimals)
{
    char tmp[64];
    int n = 0;
    if (!is_finite(v)) {
        tmp[n++] = '-'; tmp[n++] = '-';
    } else {
        if (decimals < 0) decimals = 0;
        if (decimals > 9) decimals = 9;
        if (v < 0) { tmp[n++] = '-'; v = -v; }
        double scale = POW10[decimals];
        double r = v * scale + 0.5;
        if (r > 9.0e18) r = 9.0e18;
        uint64_t q = (uint64_t)r;
        uint64_t ip = q / (uint64_t)scale, fp = q % (uint64_t)scale;
        if (q == 0 && n == 1) n = 0; /* no "-0" */
        n += uj_fmt_u64(tmp + n, ip);
        if (decimals > 0) {
            tmp[n++] = '.';
            char f[21];
            int fl = uj_fmt_u64(f, fp);
            for (int k = fl; k < decimals; k++) tmp[n++] = '0';
            for (int k = 0; k < fl; k++) tmp[n++] = f[k];
        }
    }
    if ((size_t)n + 1 > cap) {
        if (cap) buf[0] = '\0';
        return 0;
    }
    uj_memcpy(buf, tmp, (size_t)n);
    buf[n] = '\0';
    return n;
}

/* ===================================================================== writer */

void uj_w_init(uj_w *w, char *buf, size_t cap)
{
    w->buf = buf;
    w->cap = cap;
    w->len = 0;
    w->overflow = 0;
    w->depth = 0;
    w->first[0] = 1;
}

static void put(uj_w *w, const char *s, size_t n)
{
    if (w->overflow || w->len + n >= w->cap) {
        w->overflow = 1;
        return;
    }
    uj_memcpy(w->buf + w->len, s, n);
    w->len += n;
}

static void putc_(uj_w *w, char c) { put(w, &c, 1); }

/* comma before an array item or object key when needed */
static void sep(uj_w *w)
{
    if (w->depth > 0) {
        if (!w->first[w->depth]) putc_(w, ',');
        w->first[w->depth] = 0;
    }
}

/* a value directly after its key needs no separator (the key wrote the colon) */
static void before_value(uj_w *w)
{
    if (w->depth > 0 && w->first[w->depth] == 2) { /* value after key */
        w->first[w->depth] = 0;
        return;
    }
    sep(w);
}

static void open_(uj_w *w, char c)
{
    before_value(w);
    putc_(w, c);
    if (w->depth + 1 >= UJ_MAX_DEPTH) {
        w->overflow = 1;
        return;
    }
    w->depth++;
    w->first[w->depth] = 1;
}

static void close_(uj_w *w, char c)
{
    putc_(w, c);
    if (w->depth > 0) w->depth--;
}

void uj_w_obj(uj_w *w) { open_(w, '{'); }
void uj_w_obj_end(uj_w *w) { close_(w, '}'); }
void uj_w_arr(uj_w *w) { open_(w, '['); }
void uj_w_arr_end(uj_w *w) { close_(w, ']'); }

static void put_escaped(uj_w *w, const char *s, size_t n)
{
    static const char HEX[] = "0123456789abcdef";
    putc_(w, '"');
    size_t i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            if (c == '"') put(w, "\\\"", 2);
            else if (c == '\\') put(w, "\\\\", 2);
            else if (c == '\n') put(w, "\\n", 2);
            else if (c == '\r') put(w, "\\r", 2);
            else if (c == '\t') put(w, "\\t", 2);
            else if (c == '\b') put(w, "\\b", 2);
            else if (c == '\f') put(w, "\\f", 2);
            else if (c < 0x20) {
                char u[6] = {'\\', 'u', '0', '0', HEX[c >> 4], HEX[c & 15]};
                put(w, u, 6);
            } else putc_(w, (char)c);
            i++;
            continue;
        }
        /* non-ASCII: \uXXXX like ensure_ascii=True (surrogate pairs above U+FFFF) */
        int k = utf8_len((const unsigned char *)s + i, n - i);
        uint32_t cp;
        if (!k) { cp = 0xFFFD; k = 1; }
        else next_cp(s, n, i, &cp);
        i += (size_t)k;
        uint32_t units[2];
        int nu = 1;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            units[0] = 0xD800 + (cp >> 10);
            units[1] = 0xDC00 + (cp & 0x3FF);
            nu = 2;
        } else {
            units[0] = cp;
        }
        for (int q = 0; q < nu; q++) {
            char u[6] = {'\\', 'u', HEX[(units[q] >> 12) & 15], HEX[(units[q] >> 8) & 15], HEX[(units[q] >> 4) & 15],
                         HEX[units[q] & 15]};
            put(w, u, 6);
        }
    }
    putc_(w, '"');
}

void uj_w_key(uj_w *w, const char *k)
{
    sep(w);
    put_escaped(w, k, uj_strlen(k));
    putc_(w, ':');
    if (w->depth > 0) w->first[w->depth] = 2;
}

void uj_w_strn(uj_w *w, const char *s, size_t n)
{
    before_value(w);
    put_escaped(w, s, n);
}

void uj_w_str(uj_w *w, const char *s) { uj_w_strn(w, s, uj_strlen(s)); }

void uj_w_int(uj_w *w, int64_t v)
{
    char b[24];
    before_value(w);
    put(w, b, (size_t)uj_fmt_i64(b, v));
}

void uj_w_uint(uj_w *w, uint64_t v)
{
    char b[24];
    before_value(w);
    put(w, b, (size_t)uj_fmt_u64(b, v));
}

void uj_w_num(uj_w *w, double v)
{
    char b[40];
    before_value(w);
    if (!is_finite(v)) w->overflow = 1; /* not representable in JSON (Python raises) */
    put(w, b, (size_t)uj_fmt_double(b, v));
}

void uj_w_bool(uj_w *w, int v)
{
    before_value(w);
    if (v) put(w, "true", 4);
    else put(w, "false", 5);
}

void uj_w_null(uj_w *w)
{
    before_value(w);
    put(w, "null", 4);
}

void uj_w_raw(uj_w *w, const char *json, size_t n)
{
    before_value(w);
    put(w, json, n);
}

void uj_w_value(uj_w *w, const uj_doc *d, int i)
{
    const uj_tok *t = &d->tok[i];
    switch (t->type) {
    case UJ_NULL: uj_w_null(w); break;
    case UJ_TRUE: uj_w_bool(w, 1); break;
    case UJ_FALSE: uj_w_bool(w, 0); break;
    case UJ_NUM:
        if (t->is_int && t->len <= 18) uj_w_int(w, uj_i64(d, i));
        else if (t->is_int) uj_w_raw(w, d->src + t->start, t->len); /* big integers stay exact */
        else uj_w_num(w, uj_num(d, i));
        break;
    case UJ_STR: {
        if (!t->has_esc) {
            uj_w_strn(w, d->src + t->start, t->len);
        } else {
            char tmp[1500];
            int n = uj_str(d, i, tmp, sizeof tmp);
            if (n < 0) w->overflow = 1;
            else uj_w_strn(w, tmp, (size_t)n);
        }
        break;
    }
    case UJ_ARR:
        uj_w_arr(w);
        for (int k = uj_first(d, i); k >= 0; k = uj_next_item(d, i, k)) uj_w_value(w, d, k);
        uj_w_arr_end(w);
        break;
    case UJ_OBJ:
        uj_w_obj(w);
        for (int k = uj_first(d, i); k >= 0; k = uj_next_key(d, i, k)) {
            char key[256];
            if (uj_str(d, k, key, sizeof key) < 0) {
                w->overflow = 1;
                break;
            }
            uj_w_key(w, key);
            uj_w_value(w, d, k + 1);
        }
        uj_w_obj_end(w);
        break;
    }
}

int uj_w_finish(uj_w *w)
{
    if (w->overflow || w->len >= w->cap) {
        if (w->cap) w->buf[w->cap - 1] = '\0';
        return -1;
    }
    w->buf[w->len] = '\0';
    return (int)w->len;
}
