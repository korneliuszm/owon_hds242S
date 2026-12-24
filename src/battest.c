#include "battest.h"

#define OL_MV 2000000  // past the meter's range

enum { K_NONE, K_AA, K_LI1, K_LI2, K_9V, K_LI3, K_LI4, K_LI6 };

static const struct {
    const char *name;
    uint8_t cells;
    int16_t empty, full;  // mV a cell at the bar's ends
} kinds[] = {
    [K_NONE] = {"", 1, 0, 1},
    [K_AA] = {"AA / AAA", 1, 900, 1500},
    [K_LI1] = {"Li-ion 18650", 1, 3300, 4200},
    [K_LI2] = {"Li-ion pack 2S", 2, 3300, 4200},
    [K_9V] = {"9V block, or empty 3S pack", 1, 0, 1},
    [K_LI3] = {"Li-ion pack 3S", 3, 3300, 4200},
    [K_LI4] = {"Li-ion pack 4S", 4, 3300, 4200},
    [K_LI6] = {"Li-ion pack 6S", 6, 3300, 4200},
};

// Upwards: a band reaches to the next one's start. An alkaline cell without a load has about 1.6 V new, 1.3 V nearly
// used, 1.1 V empty (a new lithium AA 1.8 V); a lithium-ion cell 4.2 V full, 3.7 V less than half, under 3.45 V next to nothing.
// Packs overlap (an empty 4S has a full 3S's voltage): each takes the voltages it is usual at, and 5S, rare, reads
// as an emptier 6S rather than a full 5S showing for an empty 6S.
#define LI(k, n, from) {from, k, BATTEST_FLAT}, {3450 * (n), k, BATTEST_LOW}, {3700 * (n), k, BATTEST_GOOD}
static const struct {
    int32_t from;
    uint8_t kind, state;
} bands[] = {
    {0, K_NONE, BATTEST_WAIT},
    {BATTEST_MIN_MV, K_AA, BATTEST_FLAT},
    {1100, K_AA, BATTEST_LOW},
    {1350, K_AA, BATTEST_GOOD},
    {1900, K_NONE, BATTEST_UNSURE},
    LI(K_LI1, 1, 2500),
    {4450, K_NONE, BATTEST_UNSURE},  // 5 V supplies
    LI(K_LI2, 2, 5500),
    {8550, K_9V, BATTEST_UNSURE},
    LI(K_LI3, 3, 9900),
    LI(K_LI4, 4, 12900),
    LI(K_LI6, 6, 17200),
    {26200, K_NONE, BATTEST_HIGH},
};
#define BANDS (sizeof bands / sizeof bands[0])
#define REVERSED BANDS

void battest_reset(struct battest *b) { *b = (struct battest){0, false, 0, 0, 0}; }

// NOW: the band shown, which holds on to HYST past its limits
static uint8_t judge(int32_t mv, uint8_t now) {
    if (mv <= -BATTEST_MIN_MV) return REVERSED;
    uint8_t s = 0;
    for (uint8_t i = 1; i < BANDS; i++) {
        int32_t from = bands[i].from, hyst = BATTEST_HYST_MV * kinds[bands[i].kind].cells;
        if (now == i) from -= hyst;
        else if (now == i - 1) from += hyst;
        if (mv >= from) s = i;
    }
    return s;
}

enum battest_state battest_state(const struct battest *b) {
    return b->band == REVERSED ? BATTEST_REVERSED : (enum battest_state)bands[b->band].state;
}

const char *battest_kind(const struct battest *b) { return b->band == REVERSED ? "" : kinds[bands[b->band].kind].name; }

// Whether MV belongs to the window that began with A: open leads and voltages past every pack needn't be steady
static bool steady(int32_t a, int32_t mv) {
    uint8_t s = judge(mv, 0);
    if (s == 0 || s == BANDS - 1) return judge(a, 0) == s;
    int32_t d = mv - a, most = BATTEST_STEADY_MV * (s == REVERSED ? 1 : kinds[bands[s].kind].cells);
    return d <= most && d >= -most;
}

void battest_feed(struct battest *b, float volts, bool ol, uint32_t now) {
    int32_t mv = ol ? OL_MV : (int32_t)(volts * 1000.0f + (volts < 0 ? -0.5f : 0.5f));
    if (!b->have || !steady(b->anchor, mv)) {
        b->have = true;
        b->anchor = mv;
        b->since = now;
        return;
    }
    if (now - b->since < BATTEST_STEADY_MS) return;
    b->band = judge(mv, b->band);  // on the reading, not the window's start: noise about a limit doesn't hold it up
    b->mv = b->band == 0 ? 0 : mv;
}

int battest_percent(const struct battest *b) {
    if (b->band == REVERSED) return 5;
    uint8_t k = bands[b->band].kind;
    int32_t p = (b->mv / kinds[k].cells - kinds[k].empty) * 100 / (kinds[k].full - kinds[k].empty);
    p = (p + 2) / 5 * 5;
    return p < 5 ? 5 : p > 100 ? 100 : (int)p;  // never empty: the colour stays visible
}
