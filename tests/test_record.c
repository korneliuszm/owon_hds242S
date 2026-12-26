// The settings record loaded through settings.c's real block table (settings_record.c): records of every length that
// earlier builds wrote load whole blocks with their trims, thermocouple settings and trend span intact, a bad block
// takes its defaults alone, and a bad core refuses the record. Only the scope's list sizes are stubbed.
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "decode_scpi.h"
#include "gen.h"
#include "gen.h"
#include "ilv.h"
#include "meterfmt.h"
#include "meteralarm.h"
#include "meterclamp.h"
#include "meterloop.h"
#include "powermgr.h"
#include "scope.h"
#include "settings_level.h"
#include "settings_log.h"
#include "settings_record.h"

static int failures, checks;

#define CHECK(cond)                                                     \
    do {                                                                \
        checks++;                                                       \
        if (!(cond)) {                                                  \
            failures++;                                                 \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                               \
    } while (0)

unsigned scope_timebase_count(void) { return 29; }
unsigned scope_range_count(void) { return 10; }
bool scope_range_settable(int r) { return r >= 0 && r < 10; }

#define BASE 0x0807B800U
static uint8_t mem[4096];
static bool fake_erase(uint32_t addr) {
    memset(mem + (addr - BASE), 0xFF, 2048);
    return true;
}
static bool fake_program(uint32_t addr, const void *data, size_t n) {
    for (size_t i = 0; i < n; i++) mem[addr - BASE + i] &= ((const uint8_t *)data)[i];
    return true;
}

// This unit's trims as the self-calibration run left them on the scope (5A, zero steps), tagged
static struct ilv_cal trims(void) {
    static const int8_t d5a[ILV_RANGES] = {12, 15, 16, 16, 14, 15, 13, 12, 12, 12};
    struct ilv_cal c;
    memset(&c, 0, sizeof c);
    for (int i = 0; i < ILV_RANGES; i++) {
        c.r[i].d5a = d5a[i];
        c.r[i].zero[0] = (int16_t)(i * 7 - 20);
        c.r[i].zero[1] = (int16_t)(15 - i * 3);
    }
    c.unit[0] = 0x5A;
    c.unit[1] = 0x3C;
    c.unit[2] = 0x99;
    return c;
}

// What a build before `ext` (0.20.0 to 0.21.1: 256 bytes, the same eleven blocks) takes from the stored record
static int load_v0_21(const struct slog_flash *fl, struct settings *out, const struct settings *defaults) {
    uint8_t raw[SETTINGS_V1K_LEN];
    uint16_t len = 0;
    if (!slog_read_any(fl, SETTINGS_VERSION, raw, sizeof raw, &len)) return -2;
    return slog_merge(out, defaults, SETTINGS_V1K_LEN, settings_blocks, 11, raw, len);
}

// The modules' boot state: a valid core, zero trims and thermocouple settings, the default trend span and probes
static struct settings boot_defaults(void) {
    struct settings s;
    memset(&s, 0, sizeof s);
    s.timebase = 16;
    s.ch1_range = 6;
    s.ch2_range = 3;
    s.trig_source = 1;
    s.trig_mv = SL_ZERO + 12;
    s.meas_ch = 1;
    s.brightness = 5;
    s.gen_duty = 50;
    s.gen_symmetry = 50;
    s.gen_freq_hz = 1000;
    s.gen_amp_mv = 1000;
    s.dec_source = 1;
    s.trend_span = METER_SPAN_DEFAULT;
    s.timed.thin = 1;  // Thin trace, on since 0.26.0
    return s;
}

// What a user set: every block differs from the defaults
static struct settings user_record(void) {
    struct settings s = boot_defaults();
    s.boot_mode = 1;
    s.timebase = 9;
    s.ch1_range = 4;
    s.ch2_range = 7;
    s.ch2_on = 1;
    s.trig_source = 2;
    s.trig_falling = 1;
    s.trig_sweep = SCOPE_SWEEP_NORMAL;
    s.trig_ac = 1;
    s.hoff = -300;
    s.trig_mv = SL_ZERO - 31;
    s.meas_on = 0x1F;
    s.meas_ch = 2;
    s.readouts = 1;
    s.brightness = 8;
    s.dim = 2;
    s.autooff = 1;
    s.meter_func = 2;
    s.gen_shape = 1;
    s.gen_duty = 30;
    s.gen_symmetry = 70;
    s.gen_freq_hz = 2500;
    s.gen_amp_mv = 700;
    s.gen_offset_mv = -300;
    s.dec_proto = 1;
    s.dec_source = 2;
    s.dec_baud = 115200;
    s.ilv = trims();
    s.meas_both = 1;
    memcpy(s.spare_tc, (const uint8_t[4]){0xF7, 40, 0, 1}, 4);  // a thermocouple block's tail from before 2026-12-01
    s.refs_more = 1, s.refs = 1, s.refs_check = 1;
    s.trend_span = METER_SPAN_1H;
    s.probe[0] = 2;
    s.probe[1] = 4;
    s.input[0] = SCOPE_IN_AC;
    s.input[1] = SCOPE_IN_GND;
    s.flags = SETTINGS_F_BWL2 | SETTINGS_F_NO_GRID | SETTINGS_F_BEEP;
    s.disp = SETTINGS_D_SPAN_RECORD | 2;  // Wake on: Scope
    s.loop_low = -400, s.loop_high = 1200 - SETTINGS_LOOP_HIGH, s.loop_unit = 3, s.loop_flags = METERLOOP_F_NAMUR;  // -40..120 °C
    return s;
}

static int load(const struct slog_flash *fl, struct settings *out, const struct settings *defaults) {
    uint8_t raw[SLOG_MAX];
    uint16_t len = 0;
    if (!slog_read_any(fl, SETTINGS_VERSION, raw, sizeof raw, &len)) return -2;
    return slog_merge(out, defaults, sizeof *out, settings_blocks, settings_block_count, raw, len);
}

static bool store(const struct slog_flash *fl, const struct settings *w, size_t len) {
    memset(mem, 0xFF, sizeof mem);
    return slog_write(fl, SETTINGS_VERSION, w, (uint16_t)len);
}

#define ALL settings_block_count

// The V12 builds before the merge of 2026-12-23 kept Show as in byte 136 of a 144-byte record
static void test_v12_record(void) {
    uint8_t raw[SETTINGS_V1F_LEN] = {0};
    for (int radix = 0; radix <= 2; radix++) {
        struct settings got = {0};
        raw[SETTINGS_V1E_LEN] = (uint8_t)radix;
        settings_from_v12(&got, raw, sizeof raw);
#ifdef BOARD_HDS242S_V12
        CHECK(got.dec_ascii == (radix == 1) && got.spare_e == (radix == 2));
#else
        CHECK(got.dec_ascii == 0 && got.spare_e == 0);
#endif
    }
    struct settings got = {0};
    settings_from_v12(&got, raw, SETTINGS_V1E_LEN);  // a record without the byte
    CHECK(got.dec_ascii == 0 && got.spare_e == 0);
}

int main(void) {
    test_v12_record();
    const struct slog_flash fl = {.mem = mem, .addr = BASE, .page = 2048, .erase = fake_erase, .program = fake_program};
    const struct settings defaults = boot_defaults();
    const struct settings w = user_record();
    struct settings r;
    CHECK(ilv_valid(&defaults.ilv) && ilv_valid(&w.ilv));
    CHECK(settings_block_count == 15 && settings_blocks[0].end == 48 && settings_blocks[1].end == 112 &&
          settings_blocks[2].end == 120 && settings_blocks[3].end == 128 && settings_blocks[4].end == 136 &&
          settings_blocks[5].end == 144 && settings_blocks[6].end == 168 && settings_blocks[7].end == 232 &&
          settings_blocks[8].end == 248 && settings_blocks[9].end == 252 &&
          settings_blocks[10].end == 256 && settings_blocks[11].end == 288 && settings_blocks[12].end == 312 &&
          settings_blocks[13].end == 328 && settings_blocks[14].end == sizeof(struct settings));

    // This build's own record: every block
    CHECK(store(&fl, &w, sizeof w));
    CHECK(load(&fl, &r, &defaults) == ALL && memcmp(&r, &w, sizeof r) == 0);
    CHECK(r.ilv.r[2].d5a == 16 && r.ilv.r[8].zero[0] == 8 * 7 - 20 && r.ilv.unit[0] == 0x5A);
    CHECK(r.meas_both == 1 && r.spare_tc[1] == 40 && r.trend_span == METER_SPAN_1H && r.probe[0] == 2 && r.probe[1] == 4);
    CHECK(r.input[0] == SCOPE_IN_AC && r.input[1] == SCOPE_IN_GND && r.flags == (SETTINGS_F_BWL2 | SETTINGS_F_NO_GRID | SETTINGS_F_BEEP));

    // The 128-byte record of the builds before the voltage warning (their SLOG_MAX): the warning at its defaults
    CHECK(store(&fl, &w, 128));
    CHECK(load(&fl, &r, &defaults) == 4 && memcmp(&r, &w, 128) == 0 && r.hv_off == 0 && r.hv_dc == 0 && r.hv_colour == 0);
    // The warning's block: thresholds 0 (default) or 10-250 V, a known colour; a bad one takes its defaults alone
    struct settings hv = w;
    hv.hv_off = 1, hv.hv_dc = 60, hv.hv_ac = 10, hv.hv_colour = METER_HV_COLOURS - 1;
    CHECK(store(&fl, &hv, sizeof hv) && load(&fl, &r, &defaults) == ALL && memcmp(&r, &hv, sizeof r) == 0);
    hv.hv_ac = 9;
    CHECK(store(&fl, &hv, sizeof hv) && load(&fl, &r, &defaults) == ALL - 1 && r.hv_off == 0 && r.hv_ac == 0 && r.flags == w.flags);
    hv.hv_ac = 251;
    CHECK(store(&fl, &hv, sizeof hv) && load(&fl, &r, &defaults) == ALL - 1 && r.hv_dc == 0);
    hv.hv_ac = 0, hv.hv_colour = METER_HV_COLOURS;
    CHECK(store(&fl, &hv, sizeof hv) && load(&fl, &r, &defaults) == ALL - 1 && r.hv_off == 0);
    hv.hv_colour = 0, hv.hv_off = 2;
    CHECK(store(&fl, &hv, sizeof hv) && load(&fl, &r, &defaults) == ALL - 1);
    // The dBm reference took a spare byte, which 0.16.0 accepts with any content: any value keeps the block (apply
    // reads one past METER_DBM_REFS as off), and a 0.16.0 record's zero is off
    hv.hv_off = 1, hv.meter_dbm = 2;
    CHECK(store(&fl, &hv, sizeof hv) && load(&fl, &r, &defaults) == ALL && r.meter_dbm == 2 && r.hv_off == 1);
    hv.meter_dbm = 0xFF;
    CHECK(store(&fl, &hv, sizeof hv) && load(&fl, &r, &defaults) == ALL && r.hv_off == 1 && meterfmt_dbm_ohms(r.meter_dbm) == 0);
    CHECK(offsetof(struct settings, meter_dbm) == offsetof(struct settings, hv_colour) + 1);

    // Acquire's block (our gateware): Record's code and Hi-res with a check; the 136-byte record before it reads as 0
    CHECK(settings_acq(&w) == 0 && w.acq_ext == 0 && w.acq_check == 0);
    struct settings aq = w;
    settings_set_acq(&aq, 4 | SETTINGS_A_HRES);
    CHECK(settings_acq(&aq) == (4 | SETTINGS_A_HRES));
    CHECK(store(&fl, &aq, sizeof aq) && load(&fl, &r, &defaults) == ALL && settings_acq(&r) == (4 | SETTINGS_A_HRES));
    CHECK(store(&fl, &aq, 136) && load(&fl, &r, &defaults) == 5 && settings_acq(&r) == 0 && memcmp(&r, &aq, 136) == 0);
    aq.acq_check ^= 1;  // a failed check: that block's defaults alone
    CHECK(settings_acq(&aq) == 0 && store(&fl, &aq, sizeof aq) && load(&fl, &r, &defaults) == ALL - 1 && r.acq_ext == 0);
    aq.persist = 1;  // Persistence shares the block: dropped with it, kept once its check is right
    CHECK(store(&fl, &aq, sizeof aq) && load(&fl, &r, &defaults) == ALL - 1 && r.persist == 0);
    settings_set_acq(&aq, 0);
    CHECK(store(&fl, &aq, sizeof aq) && load(&fl, &r, &defaults) == ALL && r.persist == 1 && settings_acq(&r) == 0);
    CHECK(offsetof(struct settings, persist) == 138 && offsetof(struct settings, segs) == 140 && defaults.persist == 0);
    for (unsigned v = 0; v < 256; v++) {  // averaging's byte, spare before: 2 to 32 captures, on or not, else nothing
        aq.avg = (uint8_t)v;
        CHECK(settings_avg(&aq) == (v < 16 && (v & 7) <= 5 ? v : 0));
    }
    for (unsigned v = 0; v < 256; v++) {  // the segments' number the same way: one of the seven, else 25
        aq.segs = (uint8_t)v;
        CHECK(settings_segs(&aq) == (v >= 1 && v <= 7 ? v - 1U : 3U));
    }
    aq.segs = 0;
    aq.avg = 0;
    aq.persist = 0;
    settings_set_acq(&aq, 5);  // past the five lengths
    CHECK(settings_acq(&aq) == 0);
    settings_set_acq(&aq, 0x10);  // a bit this build doesn't know
    CHECK(settings_acq(&aq) == 0 && store(&fl, &aq, sizeof aq) && load(&fl, &r, &defaults) == ALL - 1);
    settings_set_acq(&aq, 0);
    CHECK(aq.acq_ext == 0 && aq.acq_check == 0);
    // A length an older build stored stays as it was under either gateware; Hi-res stays stored under stock's, which
    // can't take it, until a mode is picked
    CHECK(settings_acq_keep(0, 4 | SETTINGS_A_HRES, true) == (4 | SETTINGS_A_HRES));
    CHECK(settings_acq_keep(0, 4 | SETTINGS_A_HRES, false) == 4 && settings_acq_keep(0, 0, false) == 0);
    CHECK(settings_acq_keep(SETTINGS_A_HRES, 3, false) == (3 | SETTINGS_A_HRES));

    // The trigger's block (our gateware's kinds): zeros are Edge with its defaults, holdoff off, and need no check;
    // set values round trip with theirs; a failed check or a value out of range takes the defaults alone; the
    // 144-byte record of the build before reads as zeros
    CHECK(settings_trig_valid(&w.trig) && w.trig.kind == 0 && w.trig.check == 0);
    struct settings tg = w;
    tg.trig = (struct settings_trig){.kind = SCOPE_TK_WINDOW, .when = SCOPE_WHEN_OUTSIDE, .nth = 9, .low_ns = 250,
                                     .up_ns = 1000000000, .hold_ns = 2000000, .level2 = -37};
    CHECK(!settings_trig_valid(&tg.trig));  // not sealed
    settings_trig_seal(&tg.trig);
    CHECK(settings_trig_valid(&tg.trig) && tg.trig.check != 0);
    CHECK(store(&fl, &tg, sizeof tg) && load(&fl, &r, &defaults) == ALL && memcmp(&r.trig, &tg.trig, sizeof r.trig) == 0);
    CHECK(store(&fl, &tg, 144) && load(&fl, &r, &defaults) == 6 && memcmp(&r, &tg, 144) == 0 && r.trig.kind == 0 &&
          r.trig.hold_ns == 0 && r.trig.check == 0);
    // Its switches: a check of their own, so a damaged byte turns them off and leaves the kind
    CHECK(settings_trig_more(&tg.trig) == 0);
    settings_trig_set_more(&tg.trig, SETTINGS_T_ALL);
    CHECK(settings_trig_valid(&tg.trig) && settings_trig_more(&tg.trig) == SETTINGS_T_ALL);
    CHECK(store(&fl, &tg, sizeof tg) && load(&fl, &r, &defaults) == ALL && settings_trig_more(&r.trig) == SETTINGS_T_ALL);
    tg.trig.more_check ^= 0x10;
    CHECK(store(&fl, &tg, sizeof tg) && load(&fl, &r, &defaults) == ALL && settings_trig_more(&r.trig) == 0 &&
          r.trig.kind == SCOPE_TK_WINDOW);
    settings_trig_set_more(&tg.trig, 0);
    CHECK(tg.trig.more == 0 && tg.trig.more_check == 0);
    struct settings_trig bad_trig = tg.trig;
    bad_trig.check ^= 0x40;
    tg.trig = bad_trig;
    CHECK(store(&fl, &tg, sizeof tg) && load(&fl, &r, &defaults) == ALL - 1 && r.trig.kind == 0 && r.trig.low_ns == 0 &&
          settings_acq(&r) == settings_acq(&tg));
    static const struct settings_trig out_of_range[] = {
        {.kind = SCOPE_TK_COUNT}, {.kind = SCOPE_TK_SERIAL}, {.when = SCOPE_WHENS}, {.low_ns = 1000000001}, {.up_ns = 1000000001},
        {.hold_ns = 1000000001}, {.level2 = 101}, {.level2 = -101},
    };
    for (unsigned i = 0; i < sizeof out_of_range / sizeof out_of_range[0]; i++) {
        tg.trig = out_of_range[i];
        settings_trig_seal(&tg.trig);
        CHECK(!settings_trig_valid(&tg.trig));
        CHECK(store(&fl, &tg, sizeof tg) && load(&fl, &r, &defaults) == ALL - 1 && r.trig.kind == 0);
    }

    // Our gateware's trims, a block of its own: zeros are none, a set with the unit's tag round trips, a failed check or
    // a trim past its limit takes none and leaves stock's alone; the 168-byte record of the build before has none
    struct ilv_cal none = {0}, own = {0}, got;
    CHECK(settings_own_trims(&w, &got) && memcmp(&got, &none, sizeof got) == 0 && w.own.check == 0);
    own.r[2] = (struct ilv_trim){.db3 = 1, .d5a = -7, .zero = {30, -900}};
    own.unit[0] = 0x5A, own.unit[2] = 3;
    struct settings ow = w;
    settings_set_own_trims(&ow, &own);
    CHECK(store(&fl, &ow, sizeof ow) && load(&fl, &r, &defaults) == ALL && memcmp(&r, &ow, sizeof r) == 0);
    CHECK(settings_own_trims(&r, &got) && memcmp(&got, &own, sizeof got) == 0 && memcmp(&r.ilv, &w.ilv, sizeof r.ilv) == 0);
    CHECK(store(&fl, &ow, 168) && load(&fl, &r, &defaults) == 7 && memcmp(&r, &ow, 168) == 0 &&
          settings_own_trims(&r, &got) && memcmp(&got, &none, sizeof got) == 0);
    ow.own.r[5].zero[1] = 1;
    CHECK(!settings_own_trims(&ow, &got) && memcmp(&got, &none, sizeof got) == 0);
    CHECK(store(&fl, &ow, sizeof ow) && load(&fl, &r, &defaults) == ALL - 1 && memcmp(&r, &ow, 168) == 0);
    own.r[2].d5a = ILV_D5A_MAX + 1;
    settings_set_own_trims(&ow, &own);
    CHECK(!settings_own_trims(&ow, &got) && store(&fl, &ow, sizeof ow) && load(&fl, &r, &defaults) == ALL - 1 &&
          settings_own_trims(&r, &got) && memcmp(&got, &none, sizeof got) == 0);

    // The 4-20 mA loop's block: zeros are the default span, 0..100.0; 0.19.0's 136 bytes and our gateware's 232 before it
    // give the defaults with all they hold; a value out of range takes that block's alone
    CHECK(offsetof(struct settings, loop_low) == 232 && defaults.loop_low == 0 && defaults.loop_high == 0);
    CHECK(store(&fl, &w, 136) && load(&fl, &r, &defaults) == 5 && memcmp(&r, &w, 136) == 0 && r.loop_low == 0 && r.loop_flags == 0);
    struct settings lp = w;
    own.r[2].d5a = -7;
    settings_set_own_trims(&lp, &own);
    CHECK(store(&fl, &lp, 232) && load(&fl, &r, &defaults) == 8 && memcmp(&r, &lp, 232) == 0 && r.loop_low == 0 && r.loop_high == 0);
    lp.loop_flags = METERLOOP_F_ALL + 1;
    CHECK(store(&fl, &lp, sizeof lp) && load(&fl, &r, &defaults) == ALL - 1 && memcmp(&r, &lp, 232) == 0 && r.loop_low == 0 && r.loop_flags == 0);
    lp = w, lp.loop_unit = METERLOOP_UNITS;
    CHECK(store(&fl, &lp, sizeof lp) && load(&fl, &r, &defaults) == ALL - 1 && r.loop_low == 0);
    lp = w, lp.loop_high = METERLOOP_MAX - SETTINGS_LOOP_HIGH;
    CHECK(store(&fl, &lp, sizeof lp) && load(&fl, &r, &defaults) == ALL && r.loop_high == lp.loop_high);
    static const int32_t bad_high[] = {METERLOOP_MAX - SETTINGS_LOOP_HIGH + 1, METERLOOP_MIN - SETTINGS_LOOP_HIGH - 1, INT32_MAX, INT32_MIN};
    for (unsigned i = 0; i < sizeof bad_high / sizeof bad_high[0]; i++) {
        lp.loop_high = bad_high[i];
        CHECK(store(&fl, &lp, sizeof lp) && load(&fl, &r, &defaults) == ALL - 1 && r.loop_high == 0);
    }
    lp = w, lp.spare_loop[0] = 0xAB;  // the spare bytes: any content, for a later field
    CHECK(store(&fl, &lp, sizeof lp) && load(&fl, &r, &defaults) == ALL && r.loop_low == -400 && r.loop_unit == 3);

    // The switches of 2026-12-14 (gen_tri, dec_ascii) at 248: the shorter records before give their defaults, zeros;
    // a value past 1 gives them alone
    CHECK(offsetof(struct settings, gen_tri) == 248 && defaults.gen_tri == 0 && defaults.dec_ascii == 0);
    struct settings sw = w;
    sw.gen_shape = GEN_RAMP, sw.gen_tri = 1, sw.dec_ascii = 1;
    CHECK(store(&fl, &sw, sizeof sw) && load(&fl, &r, &defaults) == ALL && r.gen_tri == 1 && r.dec_ascii == 1 && r.gen_symmetry == 70);
    CHECK(store(&fl, &sw, 136) && load(&fl, &r, &defaults) == 5 && memcmp(&r, &sw, 136) == 0 && r.gen_tri == 0 && r.dec_ascii == 0);
    CHECK(store(&fl, &sw, 248) && load(&fl, &r, &defaults) == 9 && memcmp(&r, &sw, 248) == 0 && r.gen_tri == 0 && r.dec_ascii == 0);
    sw.dec_ascii = 2;
    CHECK(store(&fl, &sw, sizeof sw) && load(&fl, &r, &defaults) == ALL - 1 && r.gen_tri == 0 && r.dec_ascii == 0);
    sw.dec_ascii = 1, sw.gen_tri = 2;
    CHECK(store(&fl, &sw, sizeof sw) && load(&fl, &r, &defaults) == ALL - 1 && r.gen_tri == 0 && memcmp(&r, &sw, 248) == 0);
    // Interpolation in that block's first spare byte (2026-12-21), which 0.20.0 to 0.21.1 write as zero and accept with
    // any content: zero, and what an older build leaves, is Sinc, and any value keeps the block
    CHECK(offsetof(struct settings, interp) == 250 && defaults.interp == 0);
    sw.gen_tri = 1;
    for (unsigned v = 0; v < 256; v++) {
        sw.interp = (uint8_t)v;
        CHECK(store(&fl, &sw, sizeof sw) && load(&fl, &r, &defaults) == ALL && r.interp == v && r.gen_tri == 1 && r.dec_ascii == 1);
    }
    CHECK(store(&fl, &sw, 248) && load(&fl, &r, &defaults) == 9 && r.interp == 0);  // a shorter record: Sinc
    sw.gen_tri = 0, sw.interp = 0;

    // The trigger point's place at 252: its own block, so a 136-byte record (0.19.0's) or 252 bytes give the centre and a
    // bad one nothing else
    CHECK(offsetof(struct settings, tref) == 252 && defaults.tref == 0);
    struct settings tp = w;
    tp.tref = 1 + SCOPE_TREF_RIGHT;
    CHECK(store(&fl, &tp, sizeof tp) && load(&fl, &r, &defaults) == ALL && r.tref == 1 + SCOPE_TREF_RIGHT);
    CHECK(store(&fl, &tp, 136) && load(&fl, &r, &defaults) == 5 && r.tref == 0 && memcmp(&r, &tp, 136) == 0);
    CHECK(store(&fl, &tp, 252) && load(&fl, &r, &defaults) == 10 && r.tref == 0 && memcmp(&r, &tp, 252) == 0);
    tp.tref = 2 + SCOPE_TREF_RIGHT;
    CHECK(store(&fl, &tp, sizeof tp) && load(&fl, &r, &defaults) == ALL - 1 && r.tref == 0 && memcmp(&r, &tp, 252) == 0);
    struct settings vd = w;  // Channel > Fine: 12 bits a channel, each apart; anything unknown is off
    memset(vd.vdiv, 0, sizeof vd.vdiv);
    for (unsigned code = 0; code < 4096; code++) {
        unsigned want = code <= 2700 || code == 4095 ? code : 0;
        settings_set_vdiv(&vd, 1, code), settings_set_vdiv(&vd, 2, 4095 - code);
        CHECK(settings_vdiv(&vd, 1) == want);
        settings_set_vdiv(&vd, 2, code), settings_set_vdiv(&vd, 1, 7);
        CHECK(settings_vdiv(&vd, 2) == want && settings_vdiv(&vd, 1) == 7);
    }
    tp.tref = 1, tp.tb_fine[1] = 0x55;  // the former spare bytes: any content
    CHECK(store(&fl, &tp, sizeof tp) && load(&fl, &r, &defaults) == ALL && r.tref == 1);

    // The block past 256 (2026-12-21), with its check over every byte of it
    CHECK(offsetof(struct settings, ext) == 256 && offsetof(struct settings, ser) == 288 && offsetof(struct settings, timed) == 312 &&
          offsetof(struct settings, i2c) == 328 && sizeof(struct settings) == 352 && sizeof(struct settings) <= SLOG_MAX);
    struct settings e = w;
    e.tref = 1, e.interp = 1, e.vernier = 1;
    CHECK(settings_ext_valid(&e.ext) && settings_clamp_factor(&e) == METERCLAMP_DEFAULT);  // zeros
    settings_set_clamp_factor(&e, 6670);
    settings_ext_seal(&e.ext);
    CHECK(store(&fl, &e, sizeof e) && load(&fl, &r, &defaults) == ALL && memcmp(&r, &e, sizeof r) == 0 && settings_clamp_factor(&r) == 6670);
    // 0.20.0 to 0.21.1 take all of the longer record they know; what they save then gives the new block's defaults here
    CHECK(load_v0_21(&fl, &r, &defaults) == 11 && memcmp(&r, &e, SETTINGS_V1K_LEN) == 0);
    CHECK(slog_write(&fl, SETTINGS_VERSION, &r, SETTINGS_V1K_LEN));  // after the longer one, in the same unit
    CHECK(load(&fl, &r, &defaults) == 11 && memcmp(&r, &e, SETTINGS_V1K_LEN) == 0 && memcmp(&r.ext, &defaults.ext, sizeof r.ext) == 0);
    CHECK(slog_write(&fl, SETTINGS_VERSION, &e, sizeof e) && load(&fl, &r, &defaults) == ALL && memcmp(&r, &e, sizeof r) == 0);
    // Any byte of it damaged loses that block alone
    for (unsigned i = 0; i < 8 * sizeof e.ext; i++) {
        struct settings bad = e;
        ((uint8_t *)&bad.ext)[i / 8] ^= (uint8_t)(1U << i % 8);
        CHECK(store(&fl, &bad, sizeof bad) && load(&fl, &r, &defaults) == ALL - 1);
        CHECK(memcmp(&r, &e, SETTINGS_V1K_LEN) == 0 && settings_clamp_factor(&r) == METERCLAMP_DEFAULT);
    }
    // The UART trigger's block: zeros the defaults, every value back, an unknown one its default alone, damage the block's
    // defaults; 0.20.0 to 0.21.1 load what is before it
    struct scope_serial ser, sb;
    CHECK(!settings_serial(&w.ser, &ser) && ser.event == SCOPE_SE_DATA && ser.qual == SCOPE_SQ_EQUAL && ser.value == 0 &&
          !ser.ascii && ser.burst == 0 && ser.idle_us == SCOPE_SER_IDLE_US);
    struct settings u = e;
    settings_set_serial(&u.ser, &ser, false, true);
    CHECK(memcmp(&u.ser, &w.ser, sizeof u.ser) == 0);
    for (uint8_t ev = 0; ev < SCOPE_SE_COUNT; ev++) {
        ser = (struct scope_serial){ev, ev % SCOPE_SQ_COUNT, (uint8_t)(255 - ev), ev & 1, SCOPE_SER_BURST_MAX - ev, SCOPE_SER_IDLE_US_MAX - ev};
        settings_set_serial(&u.ser, &ser, true, ev & 1);
        CHECK(u.ser.ac == (ev & 1));
        CHECK(store(&fl, &u, sizeof u) && load(&fl, &r, &defaults) == ALL && settings_serial(&r.ser, &sb) && !memcmp(&ser, &sb, sizeof ser));
        CHECK(load_v0_21(&fl, &r, &defaults) == 11 && memcmp(&r, &e, SETTINGS_V1K_LEN) == 0);
    }
    CHECK(store(&fl, &u, SETTINGS_V1L_LEN) && load(&fl, &r, &defaults) == ALL - 3 && !settings_serial(&r.ser, &sb) && !memcmp(&r.ext, &e.ext, sizeof e.ext));
    for (unsigned i = 0; i < 8 * sizeof u.ser; i++) {
        struct settings bad = u;
        ((uint8_t *)&bad.ser)[i / 8] ^= (uint8_t)(1U << i % 8);
        CHECK(store(&fl, &bad, sizeof bad) && load(&fl, &r, &defaults) == ALL - 1);
        CHECK(memcmp(&r, &u, SETTINGS_V1L_LEN) == 0 && !settings_serial(&r.ser, &sb) && sb.burst == 0);
    }
    CHECK(store(&fl, &u, SETTINGS_V1M_LEN) && load(&fl, &r, &defaults) == ALL - 2 && !memcmp(&r, &u, SETTINGS_V1M_LEN));  // 0.25.0's
    // The I2C trigger's the same way
    struct scope_i2c ic, ib;
    static const struct scope_i2c no_i2c;
    CHECK(!settings_i2c(&w.i2c, &ic) && !memcmp(&ic, &no_i2c, sizeof ic));
    struct settings v = u;
    settings_set_i2c(&v.i2c, &ic, 1, false, true, 77);
    CHECK(memcmp(&v.i2c, &w.i2c, sizeof v.i2c) == 0);
    for (uint8_t ev = 0; ev < SCOPE_IE_COUNT; ev++) {
        ic = (struct scope_i2c){ev, ev % SCOPE_ID_COUNT, ev % SCOPE_IA_COUNT, ev % SCOPE_SQ_COUNT, (uint8_t)(127 - ev), 0x7F, (uint8_t)(255 - ev),
                                0xF0, ev, 0xFF, (uint16_t)(SCOPE_I2C_BYTE_MAX - ev)};
        settings_set_i2c(&v.i2c, &ic, 1 + (ev & 1), true, ev & 1, ev * -30000);
        CHECK(v.i2c.sda == (ev & 1) && v.i2c.ac == (ev & 1) && v.i2c.other == ev * -30000);
        CHECK(store(&fl, &v, sizeof v) && load(&fl, &r, &defaults) == ALL && !memcmp(&r, &v, sizeof r) && settings_i2c(&r.i2c, &ib) &&
              !memcmp(&ic, &ib, sizeof ic));
        CHECK(load_v0_21(&fl, &r, &defaults) == 11 && memcmp(&r, &e, SETTINGS_V1K_LEN) == 0);
    }
    for (unsigned i = 0; i < 8 * sizeof v.i2c; i++) {
        struct settings bad = v;
        ((uint8_t *)&bad.i2c)[i / 8] ^= (uint8_t)(1U << i % 8);
        CHECK(store(&fl, &bad, sizeof bad) && load(&fl, &r, &defaults) == ALL - 1);
        CHECK(memcmp(&r, &v, SETTINGS_V1M_LEN) == 0 && !settings_i2c(&r.i2c, &ib) && !memcmp(&ib, &no_i2c, sizeof ib));
    }
    struct settings_i2c odd_i2c = {.on = 2, .event = SCOPE_IE_COUNT, .dir = SCOPE_ID_COUNT, .ack = SCOPE_IA_COUNT, .qual = SCOPE_SQ_COUNT,
                               .addr = 0x85, .addr_mask = 0xFF, .nth = SCOPE_I2C_BYTE_MAX + 1};
    CHECK(!settings_i2c(&odd_i2c, &ib) && !memcmp(&ib, &(struct scope_i2c){.addr = 5, .addr_mask = 0x7F}, sizeof ib));
    struct settings_serial unknown = {.idle_us = SCOPE_SER_IDLE_US_MAX + 1, .burst = SCOPE_SER_BURST_MAX + 1, .on = 2,
                                  .event = SCOPE_SE_COUNT + 1, .qual = SCOPE_SQ_COUNT, .value = 7, .ascii = 2};
    CHECK(!settings_serial(&unknown, &sb) && sb.event == SCOPE_SE_DATA && sb.qual == 0 && sb.value == 7 && !sb.ascii &&
          sb.burst == 0 && sb.idle_us == SCOPE_SER_IDLE_US);
    // The timed pulse's block: zeros the defaults, times back in their units, an unknown one its default, damage the defaults
    struct gentime hi, lo;
    CHECK(!settings_timed(&w.timed, &hi, &lo) && gentime_ns(hi) == 1000000 && gentime_ns(lo) == 9000000);
    settings_set_timed(&u.timed, hi, lo, false);
    u.timed.thin = w.timed.thin;  // settings.c puts it back after the times
    CHECK(memcmp(&u.timed, &w.timed, sizeof u.timed) == 0);
    settings_set_timed(&u.timed, (struct gentime){GENTIME_MILLI_MAX, GENTIME_S}, (struct gentime){1000, GENTIME_US}, true);
    CHECK(store(&fl, &u, sizeof u) && load(&fl, &r, &defaults) == ALL && settings_timed(&r.timed, &hi, &lo));
    CHECK(hi.milli == GENTIME_MILLI_MAX && hi.unit == GENTIME_S && lo.milli == 1000 && lo.unit == GENTIME_US);
    CHECK(store(&fl, &u, SETTINGS_V1M_LEN) && load(&fl, &r, &defaults) == ALL - 2 && !settings_timed(&r.timed, &hi, &lo) && !memcmp(&r.ser, &u.ser, sizeof u.ser));
    for (unsigned i = 0; i < 8 * (offsetof(struct settings_timed, check) + 1); i++) {
        struct settings bad = u;
        ((uint8_t *)&bad.timed)[i / 8] ^= (uint8_t)(1U << i % 8);
        CHECK(store(&fl, &bad, sizeof bad) && load(&fl, &r, &defaults) == ALL - 1);
        CHECK(memcmp(&r, &u, SETTINGS_V1M_LEN) == 0 && !settings_timed(&r.timed, &hi, &lo) && lo.milli == 9000);
    }
    // Thin trace in its first spare byte (2026-12-24): off in the builds before, any content keeps the block, and Show as
    // Dec at 251, where upstream keeps it, stays Dec
    CHECK(offsetof(struct settings_timed, thin) == 10 && defaults.timed.thin == 1);
    u.timed.thin = 0x77, u.spare_e = 1;
    CHECK(store(&fl, &u, sizeof u) && load(&fl, &r, &defaults) == ALL && r.timed.thin == 0x77 && r.spare_e == 1);
    CHECK(settings_timed(&r.timed, &hi, &lo) && hi.milli == GENTIME_MILLI_MAX);
    u.timed.thin = 0, u.spare_e = 0;
    struct settings_timed strange = {.high = 999, .low = 3U << 24 | 5000, .on = 2};  // under 1 us; no such unit
    CHECK(!settings_timed(&strange, &hi, &lo) && hi.milli == 1000 && hi.unit == GENTIME_MS && lo.milli == 9000 && lo.unit == GENTIME_MS);
    // Dim after's two longest: 5 min in the core, which the builds before take, and the choice here while the core says so
    struct settings d = e;
    for (unsigned c = 0; c < PM_DIM_CHOICES; c++) {
        settings_set_dim(&d, c);
        settings_ext_seal(&d.ext);
        CHECK(d.dim == (c < 3 ? c : 3) && store(&fl, &d, sizeof d) && load(&fl, &r, &defaults) == ALL && settings_dim(&r) == c);
        CHECK(load_v0_21(&fl, &r, &defaults) == 11 && r.dim == d.dim);
    }
    for (uint8_t core = 0; core < 3; core++) {  // a choice made since without dim_more wins
        d.dim = core;
        CHECK(settings_dim(&d) == core);
    }
    d.dim = 3, d.ext.dim_more = PM_DIM_CHOICES - 3;  // a later build's choice: 5 min
    CHECK(settings_dim(&d) == 3);
    d.ext.dim_more = 255;
    CHECK(settings_dim(&d) == 3);
    d.dim = 4;  // the core refuses what the older builds refuse
    CHECK(store(&fl, &d, sizeof d) && load(&fl, &r, &defaults) == -1);
    // The alarm: to the last digit, or not at all, limits and all, when any of it is unknown (a later build's unit)
    struct meteralarm al = {99999999, -12345678, METERALARM_OUTSIDE, METERALARM_UNITS - 1}, back;
    settings_alarm(&e, &back);
    CHECK(back.mode == METERALARM_OFF && back.high == 0);
    settings_set_alarm(&e, &al);
    settings_ext_seal(&e.ext);
    CHECK(store(&fl, &e, sizeof e) && load(&fl, &r, &defaults) == ALL);
    settings_alarm(&r, &back);
    CHECK(back.high == al.high && back.low == al.low && back.mode == al.mode && back.unit == al.unit);
    CHECK(load_v0_21(&fl, &r, &defaults) == 11 && memcmp(&r, &e, SETTINGS_V1K_LEN) == 0);
    e.ext.alarm_unit = METERALARM_UNITS;
    settings_ext_seal(&e.ext);
    CHECK(store(&fl, &e, sizeof e) && load(&fl, &r, &defaults) == ALL && settings_clamp_factor(&r) == 6670);
    settings_alarm(&r, &back);
    CHECK(back.mode == METERALARM_OFF && back.high == 0 && back.low == 0 && back.unit == 0);
    settings_set_alarm(&e, &al);
    // A later build's field in the spare bytes, and a record longer still: this build's own fields count
    e.ext.spare[0] = 0x5A, e.ext.spare[sizeof e.ext.spare - 1] = 3;
    settings_ext_seal(&e.ext);
    uint8_t longer[sizeof e + 64];
    memset(longer, 0xA5, sizeof longer);
    memcpy(longer, &e, sizeof e);
    memset(mem, 0xFF, sizeof mem);
    CHECK(slog_write(&fl, SETTINGS_VERSION, longer, sizeof longer) && load(&fl, &r, &defaults) == ALL && memcmp(&r, &e, sizeof r) == 0);
    CHECK(settings_clamp_factor(&r) == 6670);
    // A factor out of range (a later build's): the default
    static const int32_t odd[] = {-1, 1, METERCLAMP_MIN - 1, METERCLAMP_MAX + 1, INT32_MIN, INT32_MAX};
    for (unsigned i = 0; i < sizeof odd / sizeof odd[0]; i++) {
        e.ext.clamp_factor = odd[i];
        settings_ext_seal(&e.ext);
        CHECK(store(&fl, &e, sizeof e) && load(&fl, &r, &defaults) == ALL && settings_clamp_factor(&r) == METERCLAMP_DEFAULT);
    }

    // The 120-byte record of the build before the trend span and the probes: they stay at their defaults
    CHECK(store(&fl, &w, 120));
    CHECK(load(&fl, &r, &defaults) == 3 && memcmp(&r, &w, 120) == 0);
    CHECK(r.trend_span == defaults.trend_span && r.probe[0] == 0 && r.probe[1] == 0 && r.input[0] == 0 && r.flags == 0);

    // A 112-byte record (the trims before the thermocouple settings): the trims intact, the settings at their defaults
    CHECK(store(&fl, &w, 112));
    CHECK(load(&fl, &r, &defaults) == 2);
    CHECK(memcmp(&r, &w, 112) == 0 && r.meas_both == 0 && memcmp(r.spare_tc, defaults.spare_tc, sizeof r.spare_tc) == 0 &&
          r.trend_span == defaults.trend_span);

    // A 48-byte record from before the trims: the trims at their defaults (zero, stock's registers)
    CHECK(store(&fl, &w, 48));
    CHECK(load(&fl, &r, &defaults) == 1 && memcmp(&r, &w, 48) == 0);
    CHECK(ilv_is_zero(&r.ilv) && ilv_valid(&r.ilv) && memcmp(r.spare_tc, defaults.spare_tc, sizeof r.spare_tc) == 0);

    // A length that ends inside a block: that block is not taken, the whole ones before it are
    CHECK(store(&fl, &w, 100));
    CHECK(load(&fl, &r, &defaults) == 1 && memcmp(&r, &w, 48) == 0 && ilv_is_zero(&r.ilv));

    // A bad block takes its defaults alone: trims past their limit, thermocouple bytes, trend span
    struct settings bad = w;
    bad.ilv.r[4].d5a = ILV_D5A_MAX + 1;
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL - 1);
    CHECK(memcmp(&r.ilv, &defaults.ilv, sizeof r.ilv) == 0 && memcmp(r.spare_tc, w.spare_tc, sizeof r.spare_tc) == 0 &&
          memcmp(&r, &w, 48) == 0 && r.trend_span == METER_SPAN_1H);
    bad = w;  // the old thermocouple block: any content in its spare bytes is taken (nothing reads them)
    memset(bad.spare_tc, 0xFF, sizeof bad.spare_tc);
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL && r.meas_both == 1);
    bad.meas_both = 2;  // Both past 1 (an old thermocouple byte): that block's defaults alone, one panel
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL - 1 && r.meas_both == 0 && r.trend_span == METER_SPAN_1H);
    // The references' bytes in the old thermocouple tail: old bytes, zeros or a failed check read as none shown
    CHECK(settings_refs(&w) == 0 && settings_refs(&defaults) == 0);
    bad = w;
    settings_set_refs(&bad, 0x125);  // R1 and R3 shown, R2 follows, source CH2
    CHECK(bad.refs == 0x25 && bad.refs_more == 1 && settings_refs(&bad) == 0x125);
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL && settings_refs(&r) == 0x125);
    bad.refs_check ^= 1;
    CHECK(settings_refs(&bad) == 0);
    settings_set_refs(&bad, 0x25);
    CHECK(settings_refs(&bad) == 0x25);
    bad.refs_more = 1;  // the source bit alone flipped: the check fails
    CHECK(settings_refs(&bad) == 0);
    bad.refs_more = 2;
    CHECK(settings_refs(&bad) == 0);
    settings_set_refs(&bad, 0);
    CHECK(bad.refs == 0 && bad.refs_more == 0 && bad.refs_check == 0 && settings_refs(&bad) == 0);
    // More switches in the same tail: the old thermocouple bytes (F7 28 00 01), zeros or a failed check read as off
    CHECK(settings_more(&w) == 0 && settings_more(&defaults) == 0);
    bad = w;
    settings_set_more(&bad, SETTINGS_M_SINGLE_SAVE);
    CHECK(bad.spare_tc[0] == 0xF7 && bad.spare_tc[1] == 40 && settings_more(&bad) == SETTINGS_M_SINGLE_SAVE);
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL && settings_more(&r) == SETTINGS_M_SINGLE_SAVE && settings_refs(&r) == 0);
    bad.spare_tc[3] ^= 1;
    CHECK(settings_more(&bad) == 0);
    bad.spare_tc[2] = 0, bad.spare_tc[3] = 0xC3;  // zero with a matching check: still off
    CHECK(settings_more(&bad) == 0);
    settings_set_more(&bad, 0xFF);  // every switch kept, none beyond them
    CHECK(settings_more(&bad) == (SETTINGS_M_SINGLE_SAVE | SETTINGS_M_CONTRAST | SETTINGS_M_DEC_TABLE | SETTINGS_M_LOGINT | SETTINGS_M_GEN_LOAD));
    settings_set_more(&bad, (uint8_t)(8U << SETTINGS_M_LOGINT_SHIFT | SETTINGS_M_CONTRAST));  // the log interval: 10 min
    CHECK((settings_more(&bad) & SETTINGS_M_LOGINT) >> SETTINGS_M_LOGINT_SHIFT == 8U && settings_more(&bad) & SETTINGS_M_CONTRAST);
    settings_set_more(&bad, 0);
    CHECK(bad.spare_tc[2] == 0 && bad.spare_tc[3] == 0 && settings_more(&bad) == 0);
    CHECK(settings_arb(&bad) == 0);  // the library shape: zeros, a failed check or an unknown shape read as 0
    settings_set_arb(&bad, SETTINGS_ARB_ON | 6U);
    CHECK(settings_arb(&bad) == (SETTINGS_ARB_ON | 6U) && settings_more(&bad) == 0);
    bad.spare_tc[1] ^= 1;
    CHECK(settings_arb(&bad) == 0);
    settings_set_arb(&bad, 0x7FU);
    CHECK(settings_arb(&bad) == 0);
    settings_set_arb(&bad, 0);
    CHECK(bad.spare_tc[0] == 0 && bad.spare_tc[1] == 0);
    bad = w;  // RS-232: UART in the core, so older builds keep the record; dec_ext gives it back
    settings_set_dec_proto(&bad, DECODE_RS485, true);  // RS-485 from a receiver's pin: the bit comes back
    CHECK(bad.dec_proto == DECODE_UART && settings_dec_proto(&bad) == DECODE_RS485 && settings_dec_rx(&bad));
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL && settings_dec_proto(&r) == DECODE_RS485 && settings_dec_rx(&r));
    settings_set_dec_proto(&bad, DECODE_RS485, false);
    CHECK(settings_dec_proto(&bad) == DECODE_RS485 && !settings_dec_rx(&bad));
    settings_set_dec_proto(&bad, DECODE_CAN, true);  // CAN and Modbus have the input too
    CHECK(settings_dec_proto(&bad) == DECODE_CAN && settings_dec_rx(&bad));
    settings_set_dec_proto(&bad, DECODE_MODBUS, true);
    CHECK(settings_dec_proto(&bad) == DECODE_MODBUS && settings_dec_rx(&bad));
    settings_set_dec_proto(&bad, DECODE_RS232, true);  // only those with an input keep the bit
    CHECK(bad.dec_proto == DECODE_UART && settings_dec_proto(&bad) == DECODE_RS232 && !settings_dec_rx(&bad));
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL && settings_dec_proto(&r) == DECODE_RS232);
    r.dec_proto = DECODE_I2C;  // an older build chose I2C and kept the bytes: the core wins
    CHECK(settings_dec_proto(&r) == DECODE_I2C);
    bad.dec_ext_check ^= 1;
    CHECK(settings_dec_proto(&bad) == DECODE_UART);
    bad.dec_ext = DECODE_PROTOS, bad.dec_ext_check = DECODE_PROTOS ^ 0x3A;  // unknown: the core's UART
    CHECK(settings_dec_proto(&bad) == DECODE_UART);
    settings_set_dec_proto(&bad, DECODE_SPI, true);
    CHECK(bad.dec_proto == DECODE_SPI && bad.dec_ext == 0 && bad.dec_ext_check == 0 && settings_dec_proto(&bad) == DECODE_SPI);
    bad.dec_proto = DECODE_RS232;  // the core itself never holds it
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == -1);
    bad = w;  // a record left in the removed thermocouple function still loads (settings.c starts it in DC V)
    bad.meter_func = SETTINGS_METER_FUNC_TEMP;
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL && r.meter_func == SETTINGS_METER_FUNC_TEMP);
    bad.meter_func = SETTINGS_METER_FUNC_TEMP + 1;
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == -1);  // past it: the core fails, every setting takes its default
    bad = w;
    bad.trend_span = METER_SPANS;
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL - 1 && r.trend_span == defaults.trend_span && memcmp(r.spare_tc, w.spare_tc, sizeof r.spare_tc) == 0);
    bad = w;  // a coupling or flag this build doesn't know: the last block takes its defaults
    bad.input[1] = SCOPE_IN_GND + 1;
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL - 1 && r.input[1] == defaults.input[1] && r.flags == defaults.flags);
    bad = w;
    bad.flags = 0x80;
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL - 1 && r.trend_span == defaults.trend_span);
    bad = w;  // display bits this build doesn't know
    bad.disp = 0x10;
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL - 1 && r.disp == defaults.disp);
    bad.disp = 6;
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL - 1 && r.disp == defaults.disp);
    bad = w;  // roll mode 3 is no mode
    bad.flags = (uint8_t)(3U << SETTINGS_F_ROLL_SHIFT);
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL - 1 && r.flags == defaults.flags);
    bad = w;  // Normal (never roll) is kept
    bad.flags = (uint8_t)(SCOPE_ROLL_OFF << SETTINGS_F_ROLL_SHIFT);
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL && r.flags == bad.flags);
    bad = w;  // Ctr, Duty and Amp in the tail's byte (kept); a row past the panel's takes the tail's defaults
    bad.meas_more = 7;
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL && r.meas_more == 7);
    bad.meas_more = 8;
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL - 1 && r.meas_more == defaults.meas_more);
    bad = w;  // a 0.7 record with Ctr in meas_on still loads whole
    bad.meas_on = 1U << 9 | 1U;
    CHECK(store(&fl, &bad, sizeof bad));
    CHECK(load(&fl, &r, &defaults) == ALL && r.meas_on == bad.meas_on);

    // A bad core refuses the record: -1, the defaults for everything
    bad = w;
    bad.timebase = 35;
    CHECK(store(&fl, &bad, sizeof bad) && load(&fl, &r, &defaults) == -1);
    bad = w;
    bad.timebase = 34;  // 1000 s from 0.10: kept (settings.c loads it as 10 s)
    CHECK(store(&fl, &bad, sizeof bad) && load(&fl, &r, &defaults) >= 0 && r.timebase == 34);
    bad = w;
    bad.ch2_on = 0;  // the trigger on CH2 with CH2 off
    CHECK(store(&fl, &bad, sizeof bad) && load(&fl, &r, &defaults) == -1);
    bad = w;
    bad.gen_freq_hz = __builtin_nan("");
    CHECK(store(&fl, &bad, sizeof bad) && load(&fl, &r, &defaults) == -1);
    bad = w;
    bad.brightness = 0;
    CHECK(store(&fl, &bad, sizeof bad) && load(&fl, &r, &defaults) == -1);

    // An older record's trigger level in mV still loads
    struct settings old = w;
    old.trig_mv = -250;
    CHECK(store(&fl, &old, sizeof old) && load(&fl, &r, &defaults) == ALL && r.trig_mv == -250);

    // Nothing stored, or another version: the defaults for everything
    memset(mem, 0xFF, sizeof mem);
    CHECK(load(&fl, &r, &defaults) == -2);
    CHECK(slog_write(&fl, SETTINGS_VERSION + 1, &w, 120));
    CHECK(load(&fl, &r, &defaults) == -2);
    printf("record: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
