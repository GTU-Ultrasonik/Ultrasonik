/*
 * Ultrasonik contract: JSON network messages (one message per UDP datagram, each with
 * type, src, session and t; the browser receives the same JSON over WebSocket).
 *
 * uc_validate checks a parsed message against the generated contract tables in one pass
 * over its members: each member is matched to its field spec once (the last occurrence
 * wins, like Python), required fields are tracked in a bit mask, and nothing is copied
 * or allocated. Unknown extra fields are allowed so that a module can add diagnostics.
 * Problem texts are the same as in the previous implementation, so logs and test vectors
 * read the same.
 */
#ifndef UC_MSG_H
#define UC_MSG_H

#include <stddef.h>
#include <stdint.h>

#include "uc_json.h"
#include "uc_spec.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UC_MAX_DATAGRAM 1400
#define UC_MAX_TOKENS 1024 /* enough for any datagram of UC_MAX_DATAGRAM bytes */
#define UC_PROBLEM_LEN 200

typedef struct {
    char text[UC_PROBLEM_LEN];
} uc_problem;

/* Full check (common fields, then the fields of the message's type). Returns the number
 * of problems found (0 = valid); at most cap are written to out (out may be NULL). */
int uc_validate(const uj_doc *d, int root, uc_problem *out, int cap);
int uc_validate_common(const uj_doc *d, int root, uc_problem *out, int cap);

/* Parses one datagram and checks the common fields. Returns 1 when the message may be
 * used; otherwise 0 and the reason ("size", "not json: syntax", "not_an_object", or the
 * first common-field problem). */
int uc_decode(uj_doc *d, const char *data, size_t n, uj_tok *toks, uint32_t cap, char *reason, size_t rcap);

/* Spec of a message type (the value of "type"), or NULL. */
const uc_msgspec *uc_message_spec(const uj_doc *d, int type_tok);
const uc_msgspec *uc_message_spec_by_name(const char *name);

/* Live parameters */
const uc_param *uc_param_by_name(const char *name);
int uc_param_index(const char *name);
/* "ok", "read_only", "unknown_param", "not_a_number" or "out_of_range" (the reasons M3 uses). */
const char *uc_check_parameter(const char *name, int is_number, double value);

/* Mode map: the mode M3 / M4 receive for a dashboard mode (NULL = not sent). */
const uc_modemap *uc_mode(const char *dashboard_mode);
const uc_command *uc_command_by_name(const char *name);

/* Enum helpers */
int uc_enum_index(int enum_id, const uj_doc *d, int str_tok); /* -1 if not a member */
const char *uc_enum_name(int enum_id, int value);

#ifdef __cplusplus
}
#endif
#endif
