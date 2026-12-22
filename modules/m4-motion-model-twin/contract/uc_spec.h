/*
 * Ultrasonik contract: the machine-readable contract (schemas/contract.json) as C tables.
 *
 * The tables are generated at build time by tools/uc_gen.c from contract.json, the single
 * source of truth, into uc_tables.c and uc_tables.h in the build directory. Programs
 * therefore never parse the schema at run time: field specs, enums, the live-parameter
 * table and the command map are constant data (flash on the boards, read-only memory on
 * the computer), and looking a message type up is a short scan over a few entries.
 */
#ifndef UC_SPEC_H
#define UC_SPEC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { UC_T_STRING = 0, UC_T_BOOL, UC_T_INT, UC_T_U32, UC_T_NUMBER, UC_T_OBJECT, UC_T_ARRAY } uc_ftype;

typedef struct uc_field {
    const char *name;
    uint8_t name_len;
    uint8_t type;      /* uc_ftype */
    uint8_t required;
    uint8_t nullable;
    uint8_t has_min;
    uint8_t has_max;
    int16_t enum_id;   /* index into uc_enums, -1 = any string */
    double min, max;
    uint32_t min_items, max_items;    /* arrays */
    const struct uc_field *items;     /* arrays: fields of each item object */
    uint8_t n_items;
} uc_field;

typedef struct {
    const char *name;
    const char *const *values;
    uint8_t n;
} uc_enum;

typedef struct {
    const char *name;
    const char *from;  /* sender module, "" when several */
    const uc_field *fields;
    uint8_t n_fields;
} uc_msgspec;

typedef struct {
    const char *name;
    const char *owner;
    const char *unit;
    const char *label;
    const char *help_what, *help_up, *help_down;
    const char *display_unit; /* "" = same as unit */
    double display_scale;     /* shown value = value * scale */
    double min, max, step, def;
} uc_param;

typedef struct {
    const char *name;
    const char *owner;
    double value;
} uc_rolimit;

typedef struct {
    const char *name;
    uint8_t owners; /* bit 1 << n for module mn */
} uc_command;

typedef struct {
    const char *mode; /* dashboard mode */
    const char *m3;   /* M3's mode, NULL = not sent to M3 */
    const char *m4;   /* M4's shape, NULL = not sent to M4 */
} uc_modemap;

typedef struct {
    const char *name;
    const char *wire; /* u8, i16, ... */
} uc_sfield;

typedef struct {
    const char *name;
    uint8_t type;
    uint8_t len;
    const uc_sfield *fields;
    uint8_t n_fields;
} uc_smsg;

extern const char uc_version[];
extern const uc_enum uc_enums[];
extern const int uc_n_enums;
extern const uc_field uc_common_fields[];
extern const int uc_n_common_fields;
extern const uc_msgspec uc_messages[];
extern const int uc_n_messages;
extern const uc_param uc_params[];
extern const int uc_n_params;
extern const uc_rolimit uc_rolimits[];
extern const int uc_n_rolimits;
extern const uc_command uc_commands[];
extern const int uc_n_commands;
extern const uc_modemap uc_modemaps[];
extern const int uc_n_modemaps;
extern const uc_smsg uc_serial[];
extern const int uc_n_serial;

#ifdef __cplusplus
}
#endif
#endif
