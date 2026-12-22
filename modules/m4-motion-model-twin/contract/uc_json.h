/*
 * Ultrasonik contract: JSON reader and writer in C99 (no allocation, no recursion
 * limit surprises, no locale dependence).
 *
 * Reader: one pass over the text fills a caller-provided token array. Every value is
 * one token; an object or array token knows how many children it has and the index
 * of the token after its subtree (next), so skipping a value is O(1). Strings are not
 * copied or decoded: a token points into the source text, and the helpers compare or
 * decode escapes only when asked. A 1400-byte datagram needs at most ~700 tokens, so
 * the gateway parses every datagram into a fixed array on the stack.
 *
 * Writer: appends compact JSON (the same bytes as Python's
 * json.dumps(separators=(",", ":"), ensure_ascii=True)) to a fixed buffer. Numbers
 * use the shortest text that reads back to the same double, formatted like Python's
 * repr(float) ("500.0", "1e-05", "1e+16"), so every program writes identical bytes.
 *
 * Build with UJ_FREESTANDING for targets without a C library (the dashboard in
 * WebAssembly): number conversion then uses the built-in routines below instead of
 * strtod/snprintf (exact for integers and for the values the dashboard shows).
 */
#ifndef UC_JSON_H
#define UC_JSON_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { UJ_NULL = 0, UJ_FALSE, UJ_TRUE, UJ_NUM, UJ_STR, UJ_ARR, UJ_OBJ } uj_type;

typedef struct {
    uint8_t type;   /* uj_type */
    uint8_t is_int; /* number without fraction or exponent ("12", not "12.0") */
    uint8_t has_esc; /* string contains a backslash escape */
    uint8_t pad;
    uint32_t start; /* byte offset of the value (strings: first byte after the quote) */
    uint32_t len;   /* bytes (strings: without quotes, escapes not decoded) */
    uint32_t size;  /* children: object members or array items */
    uint32_t next;  /* index of the first token after this value's subtree */
} uj_tok;

typedef enum {
    UJ_OK = 0,
    UJ_E_EMPTY,     /* no value */
    UJ_E_SYNTAX,    /* not JSON */
    UJ_E_STRING,    /* bad escape, control character or invalid UTF-8 */
    UJ_E_NUMBER,    /* malformed number (also NaN, Infinity) */
    UJ_E_DEPTH,     /* nested deeper than the limit */
    UJ_E_TOKENS,    /* more values than token slots */
    UJ_E_TRAILING   /* text after the value */
} uj_err;

typedef struct {
    const char *src;
    size_t src_len;
    uj_tok *tok;
    uint32_t n;   /* tokens used */
    uint32_t cap; /* token slots */
} uj_doc;

#define UJ_MAX_DEPTH 64

/* Parses src[0..len) into toks[0..cap). Returns UJ_OK and doc->n > 0 on success. */
uj_err uj_parse(uj_doc *doc, const char *src, size_t len, uj_tok *toks, uint32_t cap);
const char *uj_err_name(uj_err e);

/* ---- navigation (indices into doc->tok; -1 = absent) ---- */
/* Value of key in object obj (the last one if a key repeats, like Python). */
int uj_get(const uj_doc *d, int obj, const char *key);
/* i-th array item, or -1 */
int uj_item(const uj_doc *d, int arr, uint32_t i);
/* Iteration over an object: k = uj_first(d, obj); while (k >= 0) { v = k + 1; ...; k = uj_next_key(d, obj, k); } */
int uj_first(const uj_doc *d, int container);
int uj_next_key(const uj_doc *d, int obj, int key);
int uj_next_item(const uj_doc *d, int arr, int item);

/* ---- values ---- */
int uj_is_num(const uj_doc *d, int i);
int uj_is_str(const uj_doc *d, int i);
int uj_is_bool(const uj_doc *d, int i);
double uj_num(const uj_doc *d, int i);    /* 0 if not a number */
int64_t uj_i64(const uj_doc *d, int i);   /* integer value (saturated), 0 if not an int */
int uj_bool(const uj_doc *d, int i);      /* 1 for true, 0 otherwise */
/* String equality with a NUL-terminated literal (escapes decoded on the fly). */
int uj_str_eq(const uj_doc *d, int i, const char *s);
/* Decodes the string into buf (UTF-8, NUL-terminated); returns its length or -1 if it does not fit. */
int uj_str(const uj_doc *d, int i, char *buf, size_t cap);
/* Raw text of any value (no copy). */
const char *uj_raw(const uj_doc *d, int i, size_t *len);

/* ---- writer ---- */
typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    int overflow;    /* set when anything did not fit; the text is then incomplete */
    uint8_t first[UJ_MAX_DEPTH]; /* per level: 1 until the first member was written */
    int depth;
} uj_w;

void uj_w_init(uj_w *w, char *buf, size_t cap);
void uj_w_obj(uj_w *w);              /* { */
void uj_w_obj_end(uj_w *w);          /* } */
void uj_w_arr(uj_w *w);              /* [ */
void uj_w_arr_end(uj_w *w);          /* ] */
void uj_w_key(uj_w *w, const char *k);
void uj_w_str(uj_w *w, const char *s);
void uj_w_strn(uj_w *w, const char *s, size_t n);
void uj_w_int(uj_w *w, int64_t v);
void uj_w_uint(uj_w *w, uint64_t v);
void uj_w_num(uj_w *w, double v);    /* Python repr; integral values as "500.0" */
void uj_w_bool(uj_w *w, int v);
void uj_w_null(uj_w *w);
void uj_w_raw(uj_w *w, const char *json, size_t n); /* an already-encoded value */
/* Copies token i of d as canonical JSON (numbers re-formatted, strings re-escaped). */
void uj_w_value(uj_w *w, const uj_doc *d, int i);
/* NUL-terminates; returns the length, or -1 on overflow. */
int uj_w_finish(uj_w *w);

/* ---- number text ---- */
/* Shortest round-trip text in Python repr style; returns the length (buf >= 32). */
int uj_fmt_double(char *buf, double v);
/* Plain integer text; returns the length (buf >= 21). */
int uj_fmt_i64(char *buf, int64_t v);
int uj_fmt_u64(char *buf, uint64_t v);
/* Fixed decimals for display (no exponent), e.g. uj_fmt_fixed(buf, 3.14159, 2) -> "3.14". */
int uj_fmt_fixed(char *buf, size_t cap, double v, int decimals);
/* Parses a JSON number (exact grammar); returns 1 on success. */
int uj_parse_double(const char *s, size_t n, double *out);

#ifdef __cplusplus
}
#endif
#endif
