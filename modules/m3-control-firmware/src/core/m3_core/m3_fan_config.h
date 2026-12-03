#ifndef M3_FAN_CONFIG_H
#define M3_FAN_CONFIG_H

#include "m3_contract.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    ct_fan_config_t min;
    ct_fan_config_t max;
} m3_fcfg_limits_t;

typedef struct {
    ct_fan_config_t value;

    bool configured;
    bool pending;
} m3_fcfg_t;

typedef enum {
    FCFG_STAGED = 0,
    FCFG_UNCHANGED,
    FCFG_NO_POLICY,
    FCFG_WRONG_STATE,
    FCFG_OUT_OF_RANGE
} m3_fcfg_result_t;

void m3_fcfg_init(m3_fcfg_t *c);

m3_fcfg_result_t m3_fcfg_stage(
    m3_fcfg_t *c,
    const ct_fan_config_t *value,
    const m3_fcfg_limits_t *limits,
    bool idle
);

bool m3_fcfg_peek(
    const m3_fcfg_t *c,
    ct_fan_config_t *out
);

void m3_fcfg_mark_sent(m3_fcfg_t *c);

#ifdef __cplusplus
}
#endif

#endif