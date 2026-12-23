// Thresholding, result list and the screen's window mapping for the serial decoders
#include "decode.h"

#include <string.h>

uint32_t dig_find(const struct dig *d, uint32_t from, int level) {
    uint8_t skip = level ? 0x00 : 0xFF;  // whole bytes without the level
    uint32_t i = from;
    while (i < d->n) {
        if ((i & 7) == 0 && i + 8 <= d->n && d->bits[i >> 3] == skip) {
            i += 8;
            continue;
        }
        if (dig_at(d, i) == level) return i;
        i++;
    }
    return d->n;
}

bool dig_levels(const int8_t *s, uint32_t n, struct dig_level *lv) {
    uint32_t hist[256] = {0};
    if (n == 0) return false;
    dig_count(s, n, hist);
    return dig_hist_levels(hist, n, lv);
}

void dig_count(const int8_t *s, uint32_t n, uint32_t hist[256]) {
    for (uint32_t i = 0; i < n; i++) hist[(uint8_t)(s[i] + 128)]++;
}

bool dig_hist_levels(const uint32_t hist[256], uint32_t n, struct dig_level *lv) {
    uint32_t trim = n / 2000, c = 0;
    int low = 0, high = 255;
    for (; low < 255; low++) {
        c += hist[low];
        if (c > trim) break;
    }
    for (c = 0; high > 0; high--) {
        c += hist[high];
        if (c > trim) break;
    }
    lv->low = low - 128;
    lv->high = high - 128;
    int swing = lv->high - lv->low, mid = (lv->high + lv->low) / 2, h = swing / 8 > 1 ? swing / 8 : 1;
    lv->lo = mid - h;
    lv->hi = mid + h;
    return swing >= DIG_MIN_SWING;
}

// BITS may be S itself: byte i/8 is written only after sample i is read (i/8 <= i)
void dig_threshold(const int8_t *s, uint32_t n, const struct dig_level *lv, bool invert, uint8_t *bits) {
    int state = s[0] > (lv->lo + lv->hi) / 2;
    dig_threshold_on(s, n, lv, invert, bits, &state);
}

void dig_threshold_on(const int8_t *s, uint32_t n, const struct dig_level *lv, bool invert, uint8_t *bits, int *st) {
    int state = *st;
    for (uint32_t i = 0; i < n; i++) {
        if (state && s[i] < lv->lo) state = 0;
        else if (!state && s[i] > lv->hi) state = 1;
        uint8_t m = (uint8_t)(1U << (i & 7));
        if (state ^ invert) bits[i >> 3] |= m;
        else bits[i >> 3] &= (uint8_t)~m;
    }
    *st = state;
}

void dec_reset(struct dec_result *r) {
    r->n = 0;
    r->overflow = false;
    r->lost = 0;
    r->good = 0;
    r->cut = 0;
}

bool dec_push(struct dec_result *r, uint32_t start, uint32_t end, uint32_t value, unsigned flags) {
    if (r->n >= r->cap) {
        r->overflow = true;
        unsigned k = 0;
        while (k < r->n && r->item[k].end < r->keep) k++;
        if (!k) {
            if (!r->cut) r->cut = start;
            return false;
        }
        r->lost = r->item[k - 1U].end;
        r->n = (uint16_t)(r->n - k);
        memmove(r->item, r->item + k, r->n * sizeof r->item[0]);
    }
    if (end > UINT16_MAX) end = UINT16_MAX;  // one past a 65536-sample record's last
    r->item[r->n++] = (struct dec_item){(uint16_t)start, (uint16_t)end, value, (uint16_t)flags};
    return true;
}

unsigned dec_visible(const struct dec_result *r, int32_t start, uint32_t step, uint32_t columns,
                     struct dec_label *out, unsigned max) {
    return dec_visible16(r, (int64_t)start * 65536, step << 16, columns, out, max);
}

unsigned dec_visible16(const struct dec_result *r, int64_t start, uint32_t step, uint32_t columns,
                       struct dec_label *out, unsigned max) {
    unsigned k = 0;
    if (step == 0 || columns == 0) return 0;
    int64_t end = start + (int64_t)step * columns;  // past the window
    for (unsigned i = 0; i < r->n && k < max; i++) {
        int64_t a = (int64_t)r->item[i].start * 65536, b = (int64_t)r->item[i].end * 65536;
        if (b < start || a >= end) continue;
        struct dec_label *l = &out[k++];
        l->cut_left = a < start;
        l->cut_right = b >= end;
        l->x0 = (uint16_t)(l->cut_left ? 0 : (uint32_t)((a - start) / step));
        l->x1 = (uint16_t)(l->cut_right ? columns - 1 : (uint32_t)((b - start) / step));
        l->value = r->item[i].value;
        l->flags = r->item[i].flags;
    }
    return k;
}
