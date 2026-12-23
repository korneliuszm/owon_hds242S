#include "meteralarm.h"

#include "meterfmt.h"
#include "ui/fonts.h"

_Static_assert((int)METERALARM_V == (int)BASE_V && (int)METERALARM_HZ == (int)BASE_HZ, "enum meter_base's order");

const char *const meteralarm_mode_names[] = {"Off", "Above", "Below", "Outside", 0};
const char *const meteralarm_unit_names[] = {"V", "mV", "A", "mA", UI_OHM, "k" UI_OHM, "M" UI_OHM, "nF", UI_MICRO "F",
                                             "Hz", "kHz", "Loop", 0};
const char *const meteralarm_scpi_units[] = {"V", "mV", "A", "mA", "Ohm", "kOhm", "MOhm", "nF", "uF", "Hz", "kHz", "Loop", 0};

static const struct {
    float scale;  // a thousandth of the unit in base units
    uint8_t qty;
} units[METERALARM_UNITS] = {
    {1e-3f, METERALARM_V},   {1e-6f, METERALARM_V},  {1e-3f, METERALARM_A},  {1e-6f, METERALARM_A},
    {1e-3f, METERALARM_OHM}, {1.0f, METERALARM_OHM}, {1e3f, METERALARM_OHM}, {1e-12f, METERALARM_F},
    {1e-9f, METERALARM_F},   {1e-3f, METERALARM_HZ}, {1.0f, METERALARM_HZ},  {1e-3f, METERALARM_LOOP},
};

static bool limit_ok(int32_t v) { return v >= -METERALARM_MAX && v <= METERALARM_MAX; }

bool meteralarm_valid(const struct meteralarm *c) {
    return limit_ok(c->high) && limit_ok(c->low) && c->mode < METERALARM_MODES && c->unit < METERALARM_UNITS;
}

enum meteralarm_qty meteralarm_qty(const struct meteralarm *c) {
    return c->unit < METERALARM_UNITS ? (enum meteralarm_qty)units[c->unit].qty : METERALARM_NONE;
}

enum meteralarm_state meteralarm_judge(const struct meteralarm *c, enum meteralarm_state was, const struct meteralarm_in *in) {
    if (c->mode == METERALARM_OFF) return METERALARM_IDLE;
    if (in->held || in->qty != meteralarm_qty(c)) return METERALARM_PAUSED;
    if (in->over > 0 && c->mode != METERALARM_BELOW) return METERALARM_HIGH;
    if (in->over < 0 && c->mode != METERALARM_ABOVE) return METERALARM_LOW;
    if (!in->live || in->over) return METERALARM_WATCH;
    float high = (float)c->high * units[c->unit].scale, low = (float)c->low * units[c->unit].scale;
    float back = METERALARM_HYST * in->digit, eps = in->digit / 10.0f;  // eps: a reading equal to a limit is inside
    if (c->mode == METERALARM_OUTSIDE) {
        if (low > high) {
            float t = low;
            low = high;
            high = t;
        }
        if (back > (high - low) / 4.0f) back = (high - low) / 4.0f;  // a narrow window can still be come back into
    }
    if (c->mode != METERALARM_BELOW && in->value > (was == METERALARM_HIGH ? high - back : high) + eps) return METERALARM_HIGH;
    if (c->mode != METERALARM_ABOVE && in->value < (was == METERALARM_LOW ? low + back : low) - eps) return METERALARM_LOW;
    return METERALARM_WATCH;
}

bool meteralarm_beep(struct meteralarm_beep *b, enum meteralarm_state s, bool busy, uint32_t now) {
    bool on = s == METERALARM_HIGH || s == METERALARM_LOW;
    if (!on || !b->on) b->beeped = false;
    b->on = on;
    if (!on || busy) return false;
    if (b->any && now - b->last < (b->beeped ? METERALARM_REPEAT_MS : METERALARM_GAP_MS)) return false;
    b->beeped = b->any = true;
    b->last = now;
    return true;
}
