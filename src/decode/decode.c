// Thresholding, result list and the screen's window mapping for the serial decoders
#include "decode.h"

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
    uint16_t hist[256] = {0};
    if (n == 0) return false;
    for (uint32_t i = 0; i < n; i++) hist[(uint8_t)(s[i] + 128)]++;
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
    for (uint32_t i = 0; i < n; i++) {
        if (state && s[i] < lv->lo) state = 0;
        else if (!state && s[i] > lv->hi) state = 1;
        uint8_t m = (uint8_t)(1U << (i & 7));
        if (state ^ invert) bits[i >> 3] |= m;
        else bits[i >> 3] &= (uint8_t)~m;
    }
}

void dec_reset(struct dec_result *r) {
    r->n = 0;
    r->overflow = false;
}

void dec_push(struct dec_result *r, uint32_t start, uint32_t end, uint32_t value, unsigned flags) {
    if (r->n >= r->cap) {
        r->overflow = true;
        return;
    }
    r->item[r->n++] = (struct dec_item){(uint16_t)start, (uint16_t)end, value, (uint16_t)flags};
}

unsigned dec_visible(const struct dec_result *r, int32_t start, uint32_t step, uint32_t columns,
                     struct dec_label *out, unsigned max) {
    unsigned k = 0;
    if (step == 0 || columns == 0) return 0;
    int32_t end = start + (int32_t)(step * columns);  // first sample past the window
    for (unsigned i = 0; i < r->n && k < max; i++) {
        int32_t a = r->item[i].start, b = r->item[i].end;
        if (b < start || a >= end) continue;
        struct dec_label *l = &out[k++];
        l->cut_left = a < start;
        l->cut_right = b >= end;
        l->x0 = (uint16_t)(l->cut_left ? 0 : (uint32_t)(a - start) / step);
        l->x1 = (uint16_t)(l->cut_right ? columns - 1 : (uint32_t)(b - start) / step);
        l->value = r->item[i].value;
        l->flags = r->item[i].flags;
    }
    return k;
}
