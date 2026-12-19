#include "ilv.h"

#include <string.h>

static bool within(int v, int max) { return v >= -max && v <= max; }

bool ilv_valid(const struct ilv_cal *c) {
    for (unsigned i = 0; i < ILV_RANGES; i++) {
        const struct ilv_trim *t = &c->r[i];
        if (!within(t->db3, ILV_DB3_MAX) || !within(t->d5a, ILV_D5A_MAX) || !within(t->zero[0], ILV_ZERO_MAX) ||
            !within(t->zero[1], ILV_ZERO_MAX)) {
            return false;
        }
    }
    return within(c->d0, ILV_D0_MAX);
}

bool ilv_is_zero(const struct ilv_cal *c) {
    static const struct ilv_cal zero;
    struct ilv_cal t = *c;
    memset(t.unit, 0, sizeof t.unit);
    return memcmp(&t, &zero, sizeof zero) == 0;
}
