#include "settings_record.h"

#include <stddef.h>

#include "decode_scpi.h"
#include "gen.h"
#include "genwave.h"
#include "meterfmt.h"
#include "modes.h"
#include "powermgr.h"
#include "scope.h"
#include "scope_ui.h"
#include "settings_level.h"

_Static_assert(offsetof(struct settings, ilv) == SETTINGS_V1_LEN, "ilv follows the 48-byte record");
_Static_assert(offsetof(struct settings, meas_both) == SETTINGS_V1B_LEN, "meas_both follows the 112-byte record");
_Static_assert(offsetof(struct settings, trend_span) == SETTINGS_V1C_LEN, "trend_span follows the 120-byte record");
_Static_assert(offsetof(struct settings, hv_off) == SETTINGS_V1D_LEN, "hv_off follows the 128-byte record");
_Static_assert(offsetof(struct settings, dec_radix) == SETTINGS_V1E_LEN, "dec_radix follows the 136-byte record");
_Static_assert(sizeof(struct settings) == 144, "struct settings has padding");
_Static_assert(sizeof(struct settings) <= SLOG_MAX, "struct settings too big for a record");

// The core block (the first 48 bytes): a bad one refuses the record. The later blocks check themselves.
static bool core_valid(const void *block) {
    const struct settings *s = block;
    return s->boot_mode < MODE_COUNT && s->timebase < SETTINGS_TIMEBASES_STORED &&
           s->ch1_range < scope_range_count() && scope_range_settable(s->ch1_range) &&
           scope_range_settable(s->ch2_range) && s->ch2_on <= 1 &&
           (s->trig_source == 1 || (s->trig_source == 2 && s->ch2_on)) && s->trig_falling <= 1 &&
           s->trig_sweep <= SCOPE_SWEEP_SINGLE && s->trig_ac <= 1 && s->hoff >= -250000000 && s->hoff <= 250000000 && settings_level_valid(s->trig_mv) &&
           s->meas_on < (1U << SCOPE_UI_MEAS_ITEMS) && (s->meas_ch == 1 || s->meas_ch == 2) && s->readouts <= 1 &&
           s->brightness >= 1 && s->brightness <= 10 && s->dim < PM_DIM_CHOICES && s->autooff < PM_OFF_CHOICES &&
           s->meter_func <= SETTINGS_METER_FUNC_TEMP && s->gen_shape <= GEN_PULSE && s->gen_duty >= 1 && s->gen_duty <= 99 &&
           s->gen_symmetry <= 100 && s->gen_freq_hz > 0 && s->gen_freq_hz <= GEN_FREQ_MAX_HZ &&  // NaN fails too
           s->gen_amp_mv >= GEN_AMP_MIN_MV && s->gen_amp_mv <= GEN_AMP_MAX_MV &&
           s->gen_offset_mv >= -GEN_OFFSET_MAX_MV && s->gen_offset_mv <= GEN_OFFSET_MAX_MV &&
           s->dec_proto <= DECODE_SPI && (s->dec_source == 1 || s->dec_source == 2) &&
           (s->dec_baud == 0 || (s->dec_baud >= 50 && s->dec_baud <= 10000000));
}

#define REFS_CHECK 0xA5U

static uint8_t refs_check(uint8_t refs, uint8_t more) { return (uint8_t)(refs ^ REFS_CHECK ^ (more ? 0x5AU : 0U)); }

uint16_t settings_refs(const struct settings *s) {
    bool ok = s->refs_more <= 1U && s->refs_check == refs_check(s->refs, s->refs_more);
    return ok ? (uint16_t)(s->refs | s->refs_more << 8) : 0U;
}

void settings_set_refs(struct settings *s, uint16_t v) {  // 0 is written as zeros, like the defaults
    s->refs = (uint8_t)v;
    s->refs_more = (uint8_t)(v >> 8 & 1U);
    s->refs_check = s->refs || s->refs_more ? refs_check(s->refs, s->refs_more) : 0U;
}

#define MORE_CHECK 0xC3U

uint8_t settings_more(const struct settings *s) {
    uint8_t v = s->spare_tc[2];
    return v && s->spare_tc[3] == (uint8_t)(v ^ MORE_CHECK) ? (uint8_t)(v & SETTINGS_M_ALL) : 0U;
}

void settings_set_more(struct settings *s, uint8_t v) {  // 0 is written as zeros, like the defaults
    s->spare_tc[2] = v;
    s->spare_tc[3] = v ? (uint8_t)(v ^ MORE_CHECK) : 0U;
}

#define ARB_CHECK 0x5CU

uint8_t settings_arb(const struct settings *s) {
    uint8_t v = s->spare_tc[0];
    bool ok = v && s->spare_tc[1] == (uint8_t)(v ^ ARB_CHECK) && (v & SETTINGS_ARB_WAVE) < GENWAVE_COUNT;
    return ok ? v : 0U;
}

void settings_set_arb(struct settings *s, uint8_t v) {
    s->spare_tc[0] = v;
    s->spare_tc[1] = v ? (uint8_t)(v ^ ARB_CHECK) : 0U;
}

#define DEC_EXT_CHECK 0x3AU

static bool dec_ext_ok(const struct settings *s) {  // dec_ext in force: checked, a known protocol, UART in the core
    uint8_t p = s->dec_ext & (uint8_t)~SETTINGS_DEC_RX;
    return p > DECODE_SPI && p < DECODE_PROTOS && s->dec_ext_check == (uint8_t)(s->dec_ext ^ DEC_EXT_CHECK) &&
           s->dec_proto == DECODE_UART;
}

uint8_t settings_dec_proto(const struct settings *s) {
    return dec_ext_ok(s) ? (uint8_t)(s->dec_ext & ~SETTINGS_DEC_RX) : s->dec_proto;
}

bool settings_dec_rx(const struct settings *s) { return dec_ext_ok(s) && (s->dec_ext & SETTINGS_DEC_RX); }

void settings_set_dec_proto(struct settings *s, uint8_t p, bool rx) {
    bool ext = p > DECODE_SPI;
    uint8_t v = (uint8_t)(p | (decode_has_input((enum decode_proto)p) && rx ? SETTINGS_DEC_RX : 0U));
    s->dec_proto = ext ? (uint8_t)DECODE_UART : p;
    s->dec_ext = ext ? v : 0U;
    s->dec_ext_check = ext ? (uint8_t)(v ^ DEC_EXT_CHECK) : 0U;
}

static bool ilv_block_valid(const void *block) { return ilv_valid(block); }
// The old thermocouple block: Both in its first byte, the rest spare (any content; older builds take any)
static bool spare_block_valid(const void *block) { return *(const uint8_t *)block <= 1; }

// The last block: the trend span, then (spare bytes before 2026-12-01, zero) the inputs, flags and more panel items
static bool tail_valid(const void *block) {
    const uint8_t *b = block;
    const uint8_t *in = b + offsetof(struct settings, input) - SETTINGS_V1C_LEN;
    return meterfmt_span_valid(block) && in[0] <= SCOPE_IN_GND && in[1] <= SCOPE_IN_GND &&
           (b[offsetof(struct settings, flags) - SETTINGS_V1C_LEN] & ~SETTINGS_F_ALL) == 0 &&
           (b[offsetof(struct settings, flags) - SETTINGS_V1C_LEN] & SETTINGS_F_ROLL_MASK) >> SETTINGS_F_ROLL_SHIFT <= SCOPE_ROLL_OFF &&
           (b[offsetof(struct settings, disp) - SETTINGS_V1C_LEN] & ~SETTINGS_D_ALL) == 0 &&
           b[offsetof(struct settings, meas_more) - SETTINGS_V1C_LEN] < 1U << (SCOPE_UI_MEAS_ITEMS - SETTINGS_MEAS_CORE);
}

// The voltage warning: a threshold 0 (default) or 10-250 V, a known colour
static bool hv_volts_ok(uint8_t v) { return v == 0 || (v >= METER_HV_MIN && v <= METER_HV_MAX); }

static bool hv_valid(const void *block) {
    const uint8_t *b = block;
#define HV(f) b[offsetof(struct settings, f) - SETTINGS_V1D_LEN]
    return HV(hv_off) <= 1 && hv_volts_ok(HV(hv_dc)) && hv_volts_ok(HV(hv_ac)) && HV(hv_colour) < METER_HV_COLOURS;
#undef HV
}

// Decode > Show as: a known radix (the spare bytes after it take any content)
static bool more_valid(const void *block) { return *(const uint8_t *)block <= DECODE_DEC; }

const struct slog_block settings_blocks[] = {
    {SETTINGS_V1_LEN, core_valid},
    {SETTINGS_V1B_LEN, ilv_block_valid},
    {SETTINGS_V1C_LEN, spare_block_valid},
    {SETTINGS_V1D_LEN, tail_valid},
    {SETTINGS_V1E_LEN, hv_valid},
    {sizeof(struct settings), more_valid},
};
const int settings_block_count = (int)(sizeof settings_blocks / sizeof settings_blocks[0]);
