#include "genuser.h"

#include "hot.h"

// Two banks: the table in force and the one a block is staged in, which becomes the table at end()
static uint16_t bank[2][GENUSER_POINTS_MAX];
static unsigned in_force;  // its bank
static unsigned points;    // its points, 0: none
static uint32_t revision;
static const void *stager;  // the owner of the block being staged, NULL: none
static uint32_t staged, expected;  // bytes so far and announced
static bool bad;            // a staged code out of range

SLOW int genuser_begin(const void *owner, uint32_t bytes) {
    if (stager && stager != owner) return -200;
    if ((bytes & 1U) || bytes / 2U < GENUSER_POINTS_MIN || bytes / 2U > GENUSER_POINTS_MAX) return -223;
    stager = owner;
    staged = 0;
    expected = bytes;
    bad = false;
    return 0;
}

void genuser_data(const void *owner, const uint8_t *p, size_t n) {
    if (!owner || owner != stager) return;
    uint8_t *b = (uint8_t *)bank[in_force ^ 1U];
    for (size_t i = 0; i < n && staged < expected; i++, staged++) {
        b[staged] = p[i];
        if (staged & 1U) {  // a code's high byte: int16, so bit 7 set is negative
            unsigned code = b[staged - 1U] | (unsigned)p[i] << 8;
            if (code > GENUSER_CODE_MAX) bad = true;
        }
    }
}

SLOW int genuser_end(const void *owner) {
    if (!owner || owner != stager) return -200;
    stager = NULL;
    if (staged != expected) return -161;  // not reached through scpi_chan.c, which counts the block itself
    if (bad) return -222;
    uint16_t *s = bank[in_force ^ 1U];
    for (unsigned i = 0; i < expected / 2U; i++) {  // the bytes as little-endian codes, on any host
        const uint8_t *b = (const uint8_t *)&s[i];
        s[i] = (uint16_t)(b[0] | b[1] << 8);
    }
    in_force ^= 1U;
    points = expected / 2U;
    revision++;
    return 0;
}

void genuser_abort(const void *owner) {
    if (owner && owner == stager) stager = NULL;
}

unsigned genuser_points(void) { return points; }
const uint16_t *genuser_codes(void) { return points ? bank[in_force] : NULL; }
uint32_t genuser_revision(void) { return revision; }
enum genuser_source genuser_source(void) { return points ? GENUSER_REMOTE : GENUSER_NONE; }

bool genuser_rate_ok(double sps) {
    return sps >= (double)GENUSER_RATE_MIN && sps <= (double)GENUSER_RATE_MAX && sps == (double)(uint32_t)sps;
}

uint16_t genuser_entry(const uint16_t *codes, unsigned n, unsigned i) {
    unsigned c = codes[(uint32_t)i * n / GENUSER_TABLE_LEN];
    if (c > GENUSER_CODE_MAX) c = GENUSER_CODE_MAX;
    return (uint16_t)((c * 0x3FFFU + GENUSER_CODE_MAX / 2U) / GENUSER_CODE_MAX);
}
