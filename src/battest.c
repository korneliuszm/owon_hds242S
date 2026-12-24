#include "battest.h"

#define OL_MV 2000000  // past the meter's range

void battest_reset(struct battest *b) { *b = (struct battest){BATTEST_WAIT, BATTEST_WAIT, false, 0, 0}; }

// NOW: the state shown, which holds on to HYST past its limits
static enum battest_state judge(int32_t mv, uint8_t now) {
    static const struct {
        int16_t from;
        uint8_t below, above;
    } limits[] = {
        {BATTEST_MIN_MV, BATTEST_WAIT, BATTEST_FLAT},
        {BATTEST_LOW_MV, BATTEST_FLAT, BATTEST_LOW},
        {BATTEST_GOOD_MV, BATTEST_LOW, BATTEST_GOOD},
        {BATTEST_MAX_MV, BATTEST_GOOD, BATTEST_HIGH},
    };
    if (mv <= -BATTEST_MIN_MV) return BATTEST_REVERSED;
    enum battest_state s = BATTEST_WAIT;
    for (unsigned i = 0; i < sizeof limits / sizeof limits[0]; i++) {
        int32_t from = limits[i].from;
        if (now == limits[i].above) from -= BATTEST_HYST_MV;
        else if (now == limits[i].below) from += BATTEST_HYST_MV;
        if (mv >= from) s = (enum battest_state)limits[i].above;
    }
    return s;
}

void battest_feed(struct battest *b, float volts, bool ol) {
    int32_t mv = ol ? OL_MV : (int32_t)(volts * 1000.0f + (volts < 0 ? -0.5f : 0.5f));
    uint8_t s = (uint8_t)judge(mv, b->state);
    int32_t d = mv - b->last_mv;
    bool again = b->have && s == b->cand;
    // Open leads and voltages far past a cell needn't be steady; a cell's reading must be, also to be shown
    if (s != BATTEST_WAIT && s != BATTEST_HIGH && (d > BATTEST_STEADY_MV || d < -BATTEST_STEADY_MV)) again = false;
    b->cand = s;
    b->last_mv = mv;
    b->have = true;
    if (!again) return;
    b->state = s;
    b->mv = s == BATTEST_WAIT ? 0 : mv;
}

int battest_percent(int32_t mv) {
    int32_t p = (mv - BATTEST_BAR_0_MV) * 100 / (BATTEST_BAR_100_MV - BATTEST_BAR_0_MV);
    p = (p + 2) / 5 * 5;
    return p < 5 ? 5 : p > 100 ? 100 : (int)p;  // never empty: the colour stays visible
}
