#include "screenfreq.h"

void sf_init(struct sf *s, int max, int min) {
    *s = (struct sf){.ok = max - min >= SF_MIN_SWING};
    s->mid = (max + min) / 2;
    s->hyst = (max - min) / 5;
}

void sf_push(struct sf *s, int v) {
    int i = s->i++;
    if (!s->ok) return;
    if (v < s->mid) {
        s->prev = v;
        if (v < s->mid - s->hyst) s->armed = true;
    } else if (s->armed && i > 0) {  // the last column was below the middle: the crossing lies between them
        float x = (float)(i - 1) + (float)(s->mid - s->prev) / (float)(v - s->prev);
        if (s->n++ == 0) s->first = x;
        s->last = x;
        s->armed = false;
    }
}

bool sf_period(const struct sf *s, float min_cols, float *cols) {
    if (!s->ok || s->n < 2) return false;
    float p = (s->last - s->first) / (float)(s->n - 1);
    if (p < min_cols || p > SF_MAX_COLS) return false;
    *cols = p;
    return true;
}
