#include "settings_record.h"

#include <stddef.h>
#include <string.h>

#include "decode_scpi.h"
#include "gen.h"
#include "genwave.h"
#include "meteralarm.h"
#include "meterclamp.h"
#include "meterfmt.h"
#include "meterloop.h"
#include "modes.h"
#include "powermgr.h"
#include "scope.h"
#include "scope_ui.h"
#include "settings_level.h"
#include "vdiv.h"

_Static_assert(offsetof(struct settings, ilv) == SETTINGS_V1_LEN, "ilv follows the 48-byte record");
_Static_assert(offsetof(struct settings, meas_both) == SETTINGS_V1B_LEN, "meas_both follows the 112-byte record");
_Static_assert(offsetof(struct settings, trend_span) == SETTINGS_V1C_LEN, "trend_span follows the 120-byte record");
_Static_assert(offsetof(struct settings, hv_off) == SETTINGS_V1D_LEN, "hv_off follows the 128-byte record");
_Static_assert(offsetof(struct settings, acq_ext) == SETTINGS_V1E_LEN, "acq_ext follows the 136-byte record");
_Static_assert(offsetof(struct settings, trig) == SETTINGS_V1F_LEN, "trig follows the 144-byte record");
_Static_assert(sizeof(struct settings_trig) == 24, "struct settings_trig has padding");
_Static_assert(offsetof(struct settings, own) == SETTINGS_V1G_LEN, "own follows the 168-byte record");
_Static_assert(sizeof(struct settings_own_trims) == 64, "struct settings_own_trims has padding");
_Static_assert(offsetof(struct settings, loop_low) == SETTINGS_V1H_LEN, "loop_low follows the 232-byte record");
_Static_assert(offsetof(struct settings, gen_tri) == SETTINGS_V1I_LEN, "gen_tri follows the 248-byte record");
_Static_assert(offsetof(struct settings, tref) == SETTINGS_V1J_LEN, "tref follows the 252-byte record");
_Static_assert(offsetof(struct settings, ext) == SETTINGS_V1K_LEN, "ext follows the 256-byte record");
_Static_assert(sizeof(struct settings_ext) == 32, "struct settings_ext has padding");
_Static_assert(offsetof(struct settings, ser) == SETTINGS_V1L_LEN, "ser follows the 288-byte record");
_Static_assert(sizeof(struct settings_serial) == 24, "struct settings_serial has padding");
_Static_assert(offsetof(struct settings, timed) == SETTINGS_V1M_LEN, "timed follows the 312-byte record");
_Static_assert(sizeof(struct settings_timed) == 16, "struct settings_timed has padding");
_Static_assert(offsetof(struct settings, i2c) == SETTINGS_V1N_LEN, "i2c follows the 328-byte record");
_Static_assert(sizeof(struct settings_i2c) == 24, "struct settings_i2c has padding");
_Static_assert(sizeof(struct settings) == 352, "struct settings has padding");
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
           s->brightness >= 1 && s->brightness <= 10 && s->dim < SETTINGS_DIMS_CORE && s->autooff < PM_OFF_CHOICES &&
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

#define ACQ_CHECK 0xA6U

static bool acq_ok(uint8_t v, uint8_t check) {
    return v == 0 ? check == 0 : check == (uint8_t)(v ^ ACQ_CHECK) && !(v & ~(SETTINGS_A_DEPTH | SETTINGS_A_HRES)) &&
                                     (v & SETTINGS_A_DEPTH) < SETTINGS_A_DEPTHS;
}

uint8_t settings_acq(const struct settings *s) { return acq_ok(s->acq_ext, s->acq_check) ? s->acq_ext : 0U; }

void settings_set_acq(struct settings *s, uint8_t v) {  // 0 is written as zeros, like the defaults
    s->acq_ext = v;
    s->acq_check = v ? (uint8_t)(v ^ ACQ_CHECK) : 0U;
}

uint8_t settings_acq_keep(uint8_t running, uint8_t stored, bool hres_kept) {
    return (uint8_t)(running | (stored & (hres_kept ? SETTINGS_A_DEPTH | SETTINGS_A_HRES : SETTINGS_A_DEPTH)));
}

uint8_t settings_avg(const struct settings *s) {
    return s->avg & ~(SETTINGS_V_LOG2 | SETTINGS_V_ON) || (s->avg & SETTINGS_V_LOG2) > SCOPE_AVG_LOG2_MAX ? 0U : s->avg;
}

unsigned settings_segs(const struct settings *s) {
    return s->segs && s->segs <= SCOPE_SEGS ? s->segs - 1U : SCOPE_SEGS_DEFAULT;
}

unsigned settings_vdiv(const struct settings *s, int ch) {
    unsigned code = ch == 2 ? s->vdiv[1] >> 4 | (unsigned)s->vdiv[2] << 4 : s->vdiv[0] | (s->vdiv[1] & 0x0FU) << 8;
    return code == VDIV_CODE_STEP || vdiv_of_code(code) ? code : 0U;
}

void settings_set_vdiv(struct settings *s, int ch, unsigned code) {
    if (ch == 2) {
        s->vdiv[1] = (uint8_t)((s->vdiv[1] & 0x0FU) | (code & 0x0FU) << 4);
        s->vdiv[2] = (uint8_t)(code >> 4);
    } else {
        s->vdiv[0] = (uint8_t)code;
        s->vdiv[1] = (uint8_t)((s->vdiv[1] & 0xF0U) | (code >> 8 & 0x0FU));
    }
}

#define TRIG_CHECK 0x6BU

// A byte over a block's fields before its check and spares; 0 when they are all zero, so zeros are the defaults
static uint8_t block_check(const void *block, size_t n, uint8_t key) {
    const uint8_t *b = block;
    uint8_t x = 0, any = 0;
    for (size_t i = 0; i < n; i++) {
        x = (uint8_t)((x << 1 | x >> 7) ^ b[i]);  // rotated, so two swapped bytes don't pass
        any |= b[i];
    }
    return any ? (uint8_t)(x ^ key) : 0U;
}

static uint8_t trig_check(const struct settings_trig *t) {
    return block_check(t, offsetof(struct settings_trig, check), TRIG_CHECK);
}

static bool trig_ns_ok(uint32_t ns) { return ns == 0 || (ns >= SCOPE_TRIG_NS_MIN && ns <= SCOPE_TRIG_NS_MAX); }

bool settings_trig_valid(const struct settings_trig *t) {
    return t->check == trig_check(t) && t->kind < SCOPE_TK_SERIAL && t->when < SCOPE_WHENS && trig_ns_ok(t->low_ns) &&
           trig_ns_ok(t->up_ns) && t->hold_ns <= SCOPE_TRIG_NS_MAX && t->level2 >= -100 && t->level2 <= 100;
}

void settings_trig_seal(struct settings_trig *t) { t->check = trig_check(t); }

#define TRIG_MORE_CHECK 0x39U

uint8_t settings_trig_more(const struct settings_trig *t) {
    return t->more && t->more_check == (uint8_t)(t->more ^ TRIG_MORE_CHECK) ? (uint8_t)(t->more & SETTINGS_T_ALL) : 0U;
}

void settings_trig_set_more(struct settings_trig *t, uint8_t v) {  // 0 is written as zeros, like the defaults
    t->more = v;
    t->more_check = v ? (uint8_t)(v ^ TRIG_MORE_CHECK) : 0U;
}

#define EXT_CHECK 0x4DU

static uint8_t ext_check(const struct settings_ext *e) { return block_check(e, offsetof(struct settings_ext, check), EXT_CHECK); }
bool settings_ext_valid(const struct settings_ext *e) { return e->check == ext_check(e); }
void settings_ext_seal(struct settings_ext *e) { e->check = ext_check(e); }

static bool ext_block_valid(const void *block) {
    struct settings_ext e;
    memcpy(&e, block, sizeof e);
    return settings_ext_valid(&e);
}

#define SERIAL_CHECK 0x53U

static uint8_t serial_check(const struct settings_serial *b) {
    return block_check(b, offsetof(struct settings_serial, check), SERIAL_CHECK);
}

static bool serial_block_valid(const void *block) {
    struct settings_serial b;
    memcpy(&b, block, sizeof b);
    return b.check == serial_check(&b);
}

bool settings_serial(const struct settings_serial *b, struct scope_serial *v) {
    memset(v, 0, sizeof *v);
    v->event = b->event >= 1U && b->event <= SCOPE_SE_COUNT ? (uint8_t)(b->event - 1U) : SCOPE_SE_DATA;
    v->qual = b->qual < SCOPE_SQ_COUNT ? b->qual : SCOPE_SQ_EQUAL;
    v->value = b->value;
    v->ascii = b->ascii == 1U;
    v->burst = b->burst <= SCOPE_SER_BURST_MAX ? b->burst : 0U;
    v->idle_us = b->idle_us >= 1U && b->idle_us <= SCOPE_SER_IDLE_US_MAX ? b->idle_us : SCOPE_SER_IDLE_US;
    return b->on == 1U;
}

void settings_set_serial(struct settings_serial *b, const struct scope_serial *v, bool on, bool ac) {
    memset(b, 0, sizeof *b);
    b->event = v->event == SCOPE_SE_DATA ? 0U : (uint8_t)(v->event + 1U);
    b->qual = v->qual;
    b->value = v->value;
    b->ascii = v->ascii;
    b->burst = (uint16_t)v->burst;
    b->idle_us = v->idle_us == SCOPE_SER_IDLE_US ? 0U : v->idle_us;
    b->on = on;
    b->ac = on && ac;
    b->check = serial_check(b);
}

#define TIMED_CHECK 0x71U

static uint8_t timed_check(const struct settings_timed *b) {
    return block_check(b, offsetof(struct settings_timed, check), TIMED_CHECK);
}

static bool timed_block_valid(const void *block) {
    struct settings_timed b;
    memcpy(&b, block, sizeof b);
    return b.check == timed_check(&b);
}

static struct gentime time_of(uint32_t v, struct gentime dflt) {
    struct gentime t = {v & 0xFFFFFFU, v >> 24};
    return gentime_ok(t) ? t : dflt;  // 0 isn't
}

static uint32_t time_word(struct gentime t, struct gentime dflt) {
    return t.milli == dflt.milli && t.unit == dflt.unit ? 0U : t.milli | t.unit << 24;
}

bool settings_timed(const struct settings_timed *b, struct gentime *high, struct gentime *low) {
    *high = time_of(b->high, SETTINGS_TIMED_HIGH);
    *low = time_of(b->low, SETTINGS_TIMED_LOW);
    return b->on == 1U;
}

void settings_set_timed(struct settings_timed *b, struct gentime high, struct gentime low, bool on) {
    memset(b, 0, sizeof *b);
    b->high = time_word(high, SETTINGS_TIMED_HIGH);
    b->low = time_word(low, SETTINGS_TIMED_LOW);
    b->on = on;
    b->check = timed_check(b);
}

#define I2C_CHECK 0x49U

static uint8_t i2c_check(const struct settings_i2c *b) { return block_check(b, offsetof(struct settings_i2c, check), I2C_CHECK); }

static bool i2c_block_valid(const void *block) {
    struct settings_i2c b;
    memcpy(&b, block, sizeof b);
    return b.check == i2c_check(&b);
}

bool settings_i2c(const struct settings_i2c *b, struct scope_i2c *v) {
    *v = (struct scope_i2c){.event = b->event < SCOPE_IE_COUNT ? b->event : 0U, .dir = b->dir < SCOPE_ID_COUNT ? b->dir : 0U,
                            .ack = b->ack < SCOPE_IA_COUNT ? b->ack : 0U, .qual = b->qual < SCOPE_SQ_COUNT ? b->qual : 0U,
                            .addr = b->addr & 0x7FU, .addr_mask = b->addr_mask & 0x7FU, .value = b->value, .mask = b->mask,
                            .value2 = b->value2, .mask2 = b->mask2, .nth = b->nth <= SCOPE_I2C_BYTE_MAX ? b->nth : 0U};
    return b->on == 1U;
}

void settings_set_i2c(struct settings_i2c *b, const struct scope_i2c *v, int sda, bool on, bool ac, int32_t other) {
    *b = (struct settings_i2c){.on = on, .ac = on && ac, .event = v->event, .dir = v->dir, .ack = v->ack, .qual = v->qual,
                               .addr = v->addr, .addr_mask = v->addr_mask, .value = v->value, .mask = v->mask, .value2 = v->value2,
                               .mask2 = v->mask2, .nth = v->nth, .sda = sda == 2, .other = on ? other : 0};
    b->check = i2c_check(b);
}

int settings_pos(const struct settings *s, int ch) {
    int n = (int8_t)(uint8_t)(s->ext.pos[ch == 2] + SCOPE_POS_DEFAULT(ch));
    return n >= -100 && n <= 100 ? n : SCOPE_POS_DEFAULT(ch);
}

void settings_set_pos(struct settings *s, int ch, int counts) { s->ext.pos[ch == 2] = (uint8_t)(counts - SCOPE_POS_DEFAULT(ch)); }

int64_t settings_far_level(int16_t v, long tip_range_mv, int64_t within_uv) {
    bool far = (v > 100 && v <= 200) || (v < -100 && v >= -200);
    return far ? (int64_t)v * tip_range_mv * 1000 / 25 : within_uv;  // not settings_level_unpack: it takes -129 on for mV
}

unsigned settings_dim(const struct settings *s) {
    unsigned c = s->dim + s->ext.dim_more;
    return s->dim == SETTINGS_DIMS_CORE - 1U && c < PM_DIM_CHOICES ? c : s->dim;
}

void settings_set_dim(struct settings *s, unsigned c) {
    s->dim = (uint8_t)(c < SETTINGS_DIMS_CORE ? c : SETTINGS_DIMS_CORE - 1U);
    s->ext.dim_more = (uint8_t)(c - s->dim);
}

int32_t settings_clamp_factor(const struct settings *s) {
    return meterclamp_valid(s->ext.clamp_factor) ? s->ext.clamp_factor : METERCLAMP_DEFAULT;
}

void settings_set_clamp_factor(struct settings *s, int32_t f) { s->ext.clamp_factor = f == METERCLAMP_DEFAULT ? 0 : f; }

// All of it or none: an alarm never comes back with other limits than it was set with
void settings_alarm(const struct settings *s, struct meteralarm *c) {
    *c = (struct meteralarm){s->ext.alarm_high, s->ext.alarm_low, s->ext.alarm_mode, s->ext.alarm_unit};
    if (!meteralarm_valid(c)) *c = (struct meteralarm){0};
}

void settings_set_alarm(struct settings *s, const struct meteralarm *c) {
    s->ext.alarm_high = c->high;
    s->ext.alarm_low = c->low;
    s->ext.alarm_mode = c->mode;
    s->ext.alarm_unit = c->unit;
}

static bool trig_block_valid(const void *block) {
    struct settings_trig t;
    memcpy(&t, block, sizeof t);
    return settings_trig_valid(&t);
}

#define OWN_CHECK 0x97U

static uint8_t own_check(const struct settings_own_trims *t) {
    return block_check(t, offsetof(struct settings_own_trims, check), OWN_CHECK);
}

static bool own_take(const struct settings_own_trims *t, struct ilv_cal *c) {
    memset(c, 0, sizeof *c);
    if (t->check != own_check(t)) return false;
    memcpy(c->r, t->r, sizeof c->r);
    memcpy(c->unit, t->unit, sizeof c->unit);
    if (ilv_valid(c)) return true;
    memset(c, 0, sizeof *c);
    return false;
}

bool settings_own_trims(const struct settings *s, struct ilv_cal *c) { return own_take(&s->own, c); }

void settings_set_own_trims(struct settings *s, const struct ilv_cal *c) {
    memcpy(s->own.r, c->r, sizeof s->own.r);
    memcpy(s->own.unit, c->unit, sizeof s->own.unit);
    s->own.check = own_check(&s->own);
}

static bool own_block_valid(const void *block) {
    struct settings_own_trims t;
    struct ilv_cal c;
    memcpy(&t, block, sizeof t);
    return own_take(&t, &c);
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

// Acquire's block: acq_ext and its check (zero, or the check)
static bool acq_valid(const void *block) {
    const uint8_t *b = block;
    return acq_ok(b[0], b[1]);
}

static bool hv_valid(const void *block) {
    const uint8_t *b = block;
#define HV(f) b[offsetof(struct settings, f) - SETTINGS_V1D_LEN]
    return HV(hv_off) <= 1 && hv_volts_ok(HV(hv_dc)) && hv_volts_ok(HV(hv_ac)) && HV(hv_colour) < METER_HV_COLOURS;
#undef HV
}

// The loop: ends within limits, a known unit and flags (the spare bytes any content, for a later field)
static bool loop_valid(const void *block) {
    struct meterloop c;
    memcpy(&c.low, block, 4);
    memcpy(&c.high, (const uint8_t *)block + 4, 4);
    if (c.high < METERLOOP_MIN - SETTINGS_LOOP_HIGH || c.high > METERLOOP_MAX - SETTINGS_LOOP_HIGH) return false;
    c.high += SETTINGS_LOOP_HIGH;
    c.unit = ((const uint8_t *)block)[8];
    c.flags = ((const uint8_t *)block)[9];
    return meterloop_valid(&c);
}

// The switches of 2026-12-14 (PR #2), each 0 or 1; the spare bytes any content
static bool switches_valid(const void *block) {
    const uint8_t *b = block;  // gen_tri, dec_ascii
    return b[0] <= 1 && b[1] <= 1;
}

// The trigger point's place (Timebase > Trig point): 0 the centre, else 1 + enum scope_tref; the spare bytes any content
static bool tref_valid(const void *block) { return *(const uint8_t *)block <= 1 + SCOPE_TREF_RIGHT; }

const struct slog_block settings_blocks[] = {
    {SETTINGS_V1_LEN, core_valid},
    {SETTINGS_V1B_LEN, ilv_block_valid},
    {SETTINGS_V1C_LEN, spare_block_valid},
    {SETTINGS_V1D_LEN, tail_valid},
    {SETTINGS_V1E_LEN, hv_valid},
    {SETTINGS_V1F_LEN, acq_valid},
    {SETTINGS_V1G_LEN, trig_block_valid},
    {SETTINGS_V1H_LEN, own_block_valid},
    {SETTINGS_V1I_LEN, loop_valid},
    {SETTINGS_V1J_LEN, switches_valid},
    {SETTINGS_V1K_LEN, tref_valid},
    {SETTINGS_V1L_LEN, ext_block_valid},
    {SETTINGS_V1M_LEN, serial_block_valid},
    {SETTINGS_V1N_LEN, timed_block_valid},
    {sizeof(struct settings), i2c_block_valid},
};
const int settings_block_count = (int)(sizeof settings_blocks / sizeof settings_blocks[0]);

// The HDS242S V12 builds before 2026-12-23 wrote 144-byte records with Decode > Show as at 136, where our gateware's
// acquisition block is now. No other build left a record of that length on that board.
void settings_from_v12(struct settings *s, const void *raw, uint16_t len) {
#ifdef BOARD_HDS242S_V12
    if (len != SETTINGS_V1F_LEN) return;
    uint8_t radix = ((const uint8_t *)raw)[SETTINGS_V1E_LEN];
    s->dec_ascii = radix == 1;
    s->spare_e = radix == 2;
#else
    (void)s, (void)raw, (void)len;
#endif
}
