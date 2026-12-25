#include "keyev.h"

#include "hot.h"
#include "keys.h"

static const char *const names[KEYEV_KEYS + 1] = {
    0, "F1", "F2", "F3", "F4", "MODE", "CH12", "HOR", "BACK", "SYSTEM", "SAVE",
    "UP", "DOWN", "LEFT", "RIGHT", "MEASURE", "AUTO", "TRIG", "PLAY",
};
// OpenOSC's names for the keys that have a counterpart, and the short forms SCPI allows
static const struct {
    const char *name;
    uint8_t key;
} aliases[] = {
    {"MENU", KEY_SYSTEM}, {"SYST", KEY_SYSTEM}, {"HOLD", KEY_PLAY}, {"REL", KEY_TRIG}, {"CH1/2", KEY_CH12},
    {"MEAS", KEY_MEASURE},
};

SLOW static bool same_name(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a >= 'a' && *a <= 'z' ? (char)(*a - 32) : *a;
        if (x != *b) return false;
    }
    return !*a && !*b;
}

SLOW int keyev_by_name(const char *name) {
    for (int i = 1; i <= KEYEV_KEYS; i++) {
        if (same_name(name, names[i])) return i;
    }
    for (unsigned i = 0; i < sizeof aliases / sizeof aliases[0]; i++) {
        if (same_name(name, aliases[i].name)) return aliases[i].key;
    }
    return 0;
}

bool keyev_is_arrow(int key) { return key >= KEY_UP && key <= KEY_RIGHT; }

void keyev_init(keyev_t *k) { *k = (keyev_t){0}; }

SLOW bool keyev_inject(keyev_t *k, int key, uint32_t ms, uint32_t now) {
    if (key < 1 || key > KEYEV_KEYS || k->inj_key) return false;
    if (!ms) ms = KEYEV_INJECT_MS;
    ms = ms < KEYEV_INJECT_MIN_MS ? KEYEV_INJECT_MIN_MS : ms > KEYEV_INJECT_MAX_MS ? KEYEV_INJECT_MAX_MS : ms;
    k->inj_key = (uint8_t)key;
    k->inj_until = now + ms;
    return true;
}

void keyev_cancel(keyev_t *k) { k->muted = true; }

static void begin(keyev_t *k, int key, bool injected, uint32_t now) {
    k->key = (uint8_t)key;
    k->injected = injected;
    k->since = now;
    k->next_at = now + KEYEV_REPEAT_FIRST_MS;
    k->gone_at = 0;
    k->reps = 0;
    k->held = k->muted = false;
}

static bool emit(keyev_event_t *ev, enum keyev_type t, const keyev_t *k, uint16_t n, uint32_t held) {
    *ev = (keyev_event_t){
        .type = (uint8_t)t, .key = k->key, .injected = k->injected, .muted = k->muted, .n = n, .held_ms = held};
    return true;
}

bool keyev_poll(keyev_t *k, int scan_key, uint32_t now, keyev_event_t *ev) {
    if (k->inj_key && (int32_t)(now - k->inj_until) >= 0) k->inj_key = 0;
    bool inj = k->inj_key != 0;
    int eff = inj ? k->inj_key : scan_key;
    if (eff < 1 || eff > KEYEV_KEYS) eff = 0;  // none, or two keys at once (stock's 19, 20), or an unknown code

    if (k->pend_key) {
        begin(k, k->pend_key, k->pend_inj, now);
        k->pend_key = 0;
        return emit(ev, KEYEV_PRESS, k, 0, 0);
    }
    if (!k->key) {
        if (!eff) return false;
        begin(k, eff, inj, now);
        return emit(ev, KEYEV_PRESS, k, 0, 0);
    }

    bool seen = eff == k->key && (!k->injected || inj);
    if (seen) {
        k->gone_at = 0;
    } else {
        if (!k->gone_at) k->gone_at = now ? now : 1;
        if (k->injected || now - k->gone_at >= KEYEV_RELEASE_MS) {  // an injected press ends on time
            emit(ev, KEYEV_RELEASE, k, (uint16_t)(k->reps + (k->held ? 1U : 0U)), now - k->since);
            k->key = 0;
            if (eff && !seen) {
                k->pend_key = (uint8_t)eff;
                k->pend_inj = inj;
            }
            return true;
        }
    }
    if (k->muted) return false;
    if (keyev_is_arrow(k->key)) {
        if ((int32_t)(now - k->next_at) >= 0) {
            k->reps++;
            k->next_at = now + KEYEV_REPEAT_MS;  // not += : after a stall (a flash erase) no burst of repeats
            return emit(ev, KEYEV_REPEAT, k, k->reps, now - k->since);
        }
    } else if (!k->held && now - k->since >= KEYEV_HOLD_MS) {
        k->held = true;
        return emit(ev, KEYEV_HOLD, k, 0, now - k->since);
    }
    return false;
}
