#include "m3_fan_config.h"
#include <string.h>

static bool in_range(
    uint16_t value,
    uint16_t min,
    uint16_t max
)
{
    return value >= min && value <= max;
}

static bool equal(
    const ct_fan_config_t *a,
    const ct_fan_config_t *b
)
{
    return
        a->kp_x1000 == b->kp_x1000 &&
        a->ki_x1000 == b->ki_x1000 &&
        a->rate_rpm_s == b->rate_rpm_s &&
        a->power_limit_pm == b->power_limit_pm;
}

void m3_fcfg_init(m3_fcfg_t *c)
{
    memset(c, 0, sizeof(*c));
}

m3_fcfg_result_t m3_fcfg_stage(
    m3_fcfg_t *c,
    const ct_fan_config_t *value,
    const m3_fcfg_limits_t *limits,
    bool idle
)
{
    if (!limits)
        return FCFG_NO_POLICY;

    if (!idle)
        return FCFG_WRONG_STATE;

    if (!in_range(
            value->kp_x1000,
            limits->min.kp_x1000,
            limits->max.kp_x1000) ||

        !in_range(
            value->ki_x1000,
            limits->min.ki_x1000,
            limits->max.ki_x1000) ||

        !in_range(
            value->rate_rpm_s,
            limits->min.rate_rpm_s,
            limits->max.rate_rpm_s) ||

        !in_range(
            value->power_limit_pm,
            limits->min.power_limit_pm,
            limits->max.power_limit_pm) ||

        value->power_limit_pm > 900)
    {
        return FCFG_OUT_OF_RANGE;
    }

    if (c->configured && equal(&c->value, value))
        return FCFG_UNCHANGED;

    c->value = *value;
    c->configured = true;
    c->pending = true;

    return FCFG_STAGED;
}

bool m3_fcfg_peek(
    const m3_fcfg_t *c,
    ct_fan_config_t *out
)
{
    if (!c->configured || !c->pending)
        return false;

    *out = c->value;

    return true;
}

void m3_fcfg_mark_sent(m3_fcfg_t *c)
{
    c->pending = false;
}