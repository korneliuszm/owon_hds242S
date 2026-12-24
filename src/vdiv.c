#include "vdiv.h"

#include "hot.h"

#define CODES 2700U  // three decades of 100-999

uint32_t vdiv_step_uv(unsigned r) {
    uint32_t uv = r % 3U == 0 ? 10000U : r % 3U == 1 ? 20000U : 50000U;
    for (r /= 3U; r; r--) uv *= 10U;
    return uv;
}

unsigned vdiv_range(uint32_t uv) {
    unsigned r = 0;
    while (r + 1U < VDIV_STEPS && vdiv_step_uv(r) < uv) r++;
    return r;
}

unsigned vdiv_nearest(uint32_t uv) {
    unsigned r = vdiv_range(uv);
    // by ratio: uv / lower against upper / uv
    return r && (uint64_t)uv * uv < (uint64_t)vdiv_step_uv(r) * vdiv_step_uv(r - 1U) ? r - 1U : r;
}

SLOW uint32_t vdiv_round(uint32_t uv) {
    if (uv < VDIV_UV_MIN) return VDIV_UV_MIN;
    if (uv > VDIV_UV_MAX) return VDIV_UV_MAX;
    uint32_t q = 100U;
    while (uv / q >= 1000U) q *= 10U;
    return (uv + q / 2U) / q * q;
}

// A unit of the second significant digit
static uint32_t quantum(uint32_t uv) {
    uint32_t q = 1000U;
    while (uv / q >= 100U) q *= 10U;
    return q;
}

SLOW uint32_t vdiv_fine_step(uint32_t uv, bool up) {
    uint32_t q = quantum(up ? uv : uv - 1U);
    uv = up ? (uv / q + 1U) * q : (uv - 1U) / q * q;
    return uv < VDIV_UV_MIN ? VDIV_UV_MIN : uv > VDIV_UV_MAX ? VDIV_UV_MAX : uv;
}

SLOW const char *vdiv_name(uint64_t uv) {
    static char bufs[4][8];
    static unsigned next;
    char *b = bufs[next++ % 4U], *p = b;
    bool kilo = uv >= 1000000000U, volts = uv >= 1000000U;
    uint32_t n = (uint32_t)(uv / (kilo ? 10000000U : volts ? 10000U : 10U)), whole = n / 100U;  // hundredths of the unit
    if (whole >= 100U) *p++ = (char)('0' + whole / 100U);
    if (whole >= 10U) *p++ = (char)('0' + whole / 10U % 10U);
    *p++ = (char)('0' + whole % 10U);
    if (n % 100U) *p++ = '.', *p++ = (char)('0' + n / 10U % 10U);
    if (n % 10U) *p++ = (char)('0' + n % 10U);
    for (const char *u = kilo ? "kV" : volts ? "V" : "mV"; *u; u++) *p++ = *u;
    *p = '\0';
    return b;
}

SLOW unsigned vdiv_code(bool fine, uint32_t uv) {
    if (!fine) return 0;
    unsigned e = 0;
    if (uv == vdiv_step_uv(vdiv_range(uv))) return VDIV_CODE_STEP;
    for (uv /= 100U; uv >= 1000U; uv /= 10U) e++;
    return e * 900U + uv - 100U + 1U;
}

SLOW uint32_t vdiv_of_code(unsigned code) {
    if (!code || code > CODES) return 0;
    uint32_t uv = ((code - 1U) % 900U + 100U) * 100U;
    for (unsigned e = (code - 1U) / 900U; e; e--) uv *= 10U;
    return uv;
}
