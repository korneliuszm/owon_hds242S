#include "settings_level.h"

static int64_t counts(int64_t level_uv, long tip_vdiv_mv) {
    int64_t div_uv = (int64_t)tip_vdiv_mv * 1000;
    return div_uv > 0 ? (level_uv * 25 + (level_uv < 0 ? -div_uv / 2 : div_uv / 2)) / div_uv : 0;
}

int16_t settings_level_far(int64_t level_uv, long tip_vdiv_mv) {
    int64_t n = counts(level_uv, tip_vdiv_mv);
    return (int16_t)(n >= -100 && n <= 100 ? 0 : n > 200 ? 200 : n < -200 ? -200 : n);
}

int16_t settings_level_pack(int64_t level_uv, long tip_vdiv_mv) {
    int64_t n = counts(level_uv, tip_vdiv_mv);
    n = n > 100 ? 100 : n < -100 ? -100 : n;
    return (int16_t)(SL_ZERO + n);
}

int64_t settings_level_unpack(int16_t v, long tip_vdiv_mv) {
    if (v < SL_COUNTS) return (int64_t)v * 1000;  // an older record: mV
    return ((int64_t)v - SL_ZERO) * tip_vdiv_mv * 1000 / 25;
}

bool settings_level_valid(int16_t v) {
    return (v >= -10000 && v <= 10000) || (v >= SL_ZERO - 100 && v <= SL_ZERO + 100);
}
