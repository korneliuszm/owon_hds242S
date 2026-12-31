// Host test of src/meterfmt.c and src/meter_scpi.c (with a fake meter.c below). Frames marked "measured" are
// the ones in Tools-Bench hds25s/docs/protocol.md; the rest are synthetic, built from stock's parser 080194E8.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "meter.h"
#include "meter_scpi.h"
#include "meterclamp.h"
#include "scpi.h"

static int failures, checks;

#define CHECK(cond)                                                     \
    do {                                                                \
        checks++;                                                       \
        if (!(cond)) {                                                  \
            failures++;                                                 \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                               \
    } while (0)

#define CHECK_STR(got, want)                                                                  \
    do {                                                                                      \
        checks++;                                                                             \
        if (strcmp((got), (want)) != 0) {                                                     \
            failures++;                                                                       \
            printf("%s:%d: \"%s\", want \"%s\"\n", __FILE__, __LINE__, (got), (want));         \
        }                                                                                     \
    } while (0)

static bool near(double a, double b) { return fabs(a - b) <= 1e-9 * (fabs(b) > 1 ? fabs(b) : 1); }

// Bytes 1-9 of a frame
#define FRAME(b1, b2, b3, b4, b5, b6, b7) {b1, b2, b3, b4, b5, b6, b7, 0xAA, 0x55}
static const uint8_t F_DCV_0001[] = FRAME(0x31, 0x00, 0x01, 0x0C, 0x01, 0x20, 0x00);   // measured: 0.0001 V
static const uint8_t F_DCV_2948[] = FRAME(0x32, 0x0B, 0x84, 0x14, 0x01, 0x20, 0x00);   // measured: 2.948 V
static const uint8_t F_DCV_M2948[] = FRAME(0x32, 0x0B, 0x84, 0x15, 0x01, 0x30, 0x00);  // measured: -2.948 V
static const uint8_t F_ACV_0064[] = FRAME(0x31, 0x00, 0x40, 0x0C, 0x02, 0x20, 0x00);   // measured: 0.0064 V AC
static const uint8_t F_OHM_OL[] = FRAME(0xB6, 0xFF, 0xFF, 0x28, 0x00, 0x20, 0x14);     // measured: OL, 100 MΩ
static const uint8_t F_CONT_OL[] = FRAME(0xB0, 0xFF, 0xFF, 0x20, 0x00, 0x20, 0x18);    // measured: continuity
static const uint8_t F_DIODE_OL[] = FRAME(0xB0, 0xFF, 0xFF, 0x0C, 0x00, 0x20, 0x02);   // measured: diode
static const uint8_t F_CAP_OL[] = FRAME(0xE0, 0xFF, 0xFF, 0x08, 0x00, 0xA0, 0x80);     // measured: 20 nF
static const uint8_t F_DCA_0[] = FRAME(0x51, 0x00, 0x00, 0x90, 0x01, 0x20, 0x00);      // measured: 10 A, zero
static const uint8_t F_DCV_1000[] = FRAME(0x34, 0x03, 0xE8, 0x20, 0x01, 0x00, 0x00);   // 1000 V range: 10.00
static const uint8_t F_ACV_750[] = FRAME(0x34, 0x00, 0x78, 0x20, 0x02, 0x00, 0x00);    // 750 V range: 1.20
static const uint8_t F_DCV_200[] = FRAME(0x33, 0x04, 0xD2, 0x10, 0x01, 0x00, 0x00);    // 200 V range: 1.234
static const uint8_t F_DCMV_012[] = FRAME(0x10, 0x00, 0x0C, 0x22, 0x01, 0x00, 0x00);   // 000.12 mV
static const uint8_t F_ACMV_760[] = FRAME(0x10, 0x02, 0xF8, 0x22, 0x02, 0x00, 0x00);   // 7.60 mV AC
static const uint8_t F_DCMA_069[] = FRAME(0x70, 0x00, 0x45, 0x20, 0x01, 0x00, 0x00);   // 000.69 mA
static const uint8_t F_KOHM[] = FRAME(0xB1, 0x26, 0x8B, 0x08, 0x00, 0x20, 0x11);       // 0.9867 kΩ
static const uint8_t F_OHM_SHORT[] = FRAME(0xB0, 0x00, 0x08, 0x20, 0x00, 0x20, 0x10);  // 0.08 Ω, leads shorted
static const uint8_t F_MOHM_20[] = FRAME(0xB5, 0x2E, 0x6C, 0x10, 0x00, 0x00, 0x14);    // 11.884 MΩ, manual
static const uint8_t F_DIODE[] = FRAME(0xB0, 0x2A, 0x1B, 0x08, 0x00, 0x20, 0x02);      // 1.0779 V
static const uint8_t F_MF[] = FRAME(0xE6, 0x10, 0xC9, 0x08, 0x00, 0x20, 0x80);         // 0.4297 mF
static const uint8_t F_MF_R7[] = FRAME(0xE7, 0x10, 0xC9, 0x08, 0x00, 0x20, 0x80);      // range 7: stock says 2mF
static const uint8_t F_UF[] = FRAME(0xE3, 0x04, 0xD2, 0x10, 0x00, 0x60, 0x80);         // 1.234 uF
static const uint8_t F_CAP_NOUNIT[] = FRAME(0xE0, 0x00, 0x10, 0x08, 0x00, 0xA0, 0x00);  // no byte 7 bit 7
static const uint8_t F_FN9[] = FRAME(0x90, 0x00, 0x10, 0x20, 0x01, 0x00, 0x00);        // µA: no function here
// AC V as frequency (command 05): the three frames dbscrN measured on an HDS2102S (dbscrN/OWON-HDS2102S-Custom-Firmware)
static const uint8_t F_HZ_50[] = FRAME(0x30, 0x13, 0x85, 0x20, 0x04, 0x30, 0x00);    // 49.97 Hz
static const uint8_t F_HZ_2K[] = FRAME(0x30, 0x4E, 0x1D, 0x08, 0x04, 0x20, 0x01);    // 1.9997 kHz
static const uint8_t F_HZ_1M5[] = FRAME(0x30, 0x3A, 0x96, 0x08, 0x04, 0x30, 0x04);   // 1.4998 MHz
static const uint8_t F_HZ_OL[] = FRAME(0x30, 0xFF, 0xFF, 0x20, 0x04, 0x20, 0x00);    // synthetic: OL
static const uint8_t F_CHIPFLAG[] = FRAME(0x31, 0x00, 0x05, 0x0C, 0x01, 0x20, 0x40);   // byte 7 bit 6

static struct meter_decoded dec(const uint8_t *raw) {
    struct meter_decoded d;
    meterfmt_decode(raw, &d);
    return d;
}

static void test_decode(void) {
    struct meter_decoded d = dec(F_DCV_0001);
    CHECK(d.func == METER_DCV && d.valid && !d.ol && d.autorange && !d.ac);
    CHECK_STR(d.text, "0.0001");
    CHECK_STR(d.unit, "V");
    CHECK_STR(d.range_label, "2V");
    CHECK(near(d.value, 1e-4));

    d = dec(F_DCV_2948);
    CHECK_STR(d.text, "2.948");
    CHECK_STR(d.range_label, "20V");
    CHECK(near(d.value, 2.948));
    d = dec(F_DCV_M2948);
    CHECK_STR(d.text, "-2.948");
    CHECK(near(d.value, -2.948));
    CHECK(d.autorange);  // byte 6 0x30: heartbeat and auto
    CHECK(!dec(F_DCV_1000).autorange);

    d = dec(F_ACV_0064);
    CHECK(d.func == METER_ACV && d.ac);
    CHECK_STR(d.text, "0.0064");
    CHECK_STR(d.range_label, "2V");

    d = dec(F_DCV_200);
    CHECK_STR(d.range_label, "200V");
    CHECK_STR(d.text, "1.234");
    d = dec(F_DCV_1000);
    CHECK_STR(d.range_label, "1000V");
    CHECK_STR(d.text, "10.00");
    d = dec(F_ACV_750);
    CHECK_STR(d.range_label, "750V");
    CHECK_STR(d.text, "1.20");

    d = dec(F_DCMV_012);
    CHECK(d.func == METER_DCMV);
    CHECK_STR(d.unit, "mV");
    CHECK_STR(d.text, "0.12");
    CHECK_STR(d.range_label, "200mV");
    CHECK(near(d.value, 1.2e-4));
    d = dec(F_ACMV_760);
    CHECK(d.func == METER_ACMV);
    CHECK_STR(d.text, "7.60");
    CHECK(near(d.value, 7.6e-3));

    d = dec(F_DCA_0);
    CHECK(d.func == METER_DCA && !d.ol);
    CHECK_STR(d.unit, "A");
    CHECK_STR(d.range_label, "10A");
    CHECK_STR(d.text, "0.000");
    CHECK(d.value == 0);
    d = dec(F_DCMA_069);
    CHECK(d.func == METER_DCMA);
    CHECK_STR(d.unit, "mA");
    CHECK_STR(d.range_label, "200mA");
    CHECK(near(d.value, 6.9e-4));

    d = dec(F_OHM_OL);
    CHECK(d.func == METER_OHM && d.ol && d.valid);
    CHECK_STR(d.text, "OL");
    CHECK_STR(d.unit, "MOHM");
    CHECK_STR(d.range_label, "100M\xCE\xA9");
    d = dec(F_KOHM);
    CHECK_STR(d.unit, "kOHM");
    CHECK_STR(d.range_label, "2k\xCE\xA9");
    CHECK(near(d.value, 986.7));
    d = dec(F_OHM_SHORT);
    CHECK_STR(d.unit, "OHM");
    CHECK_STR(d.range_label, "200\xCE\xA9");
    CHECK(near(d.value, 0.08));
    d = dec(F_MOHM_20);
    CHECK_STR(d.range_label, "20M\xCE\xA9");
    CHECK(near(d.value, 11.884e6) && !d.autorange);

    d = dec(F_CONT_OL);
    CHECK(d.func == METER_CONT && d.ol);
    CHECK_STR(d.unit, "OHM");
    CHECK_STR(d.range_label, " ");
    d = dec(F_DIODE_OL);
    CHECK(d.func == METER_DIODE && d.ol);
    CHECK_STR(d.unit, "V");
    CHECK_STR(d.range_label, " ");
    d = dec(F_DIODE);
    CHECK(near(d.value, 1.0779));

    d = dec(F_CAP_OL);
    CHECK(d.func == METER_CAP && d.ol && d.autorange);
    CHECK_STR(d.unit, "nF");
    CHECK_STR(d.range_label, "20nF");
    d = dec(F_MF);
    CHECK_STR(d.unit, "mF");
    CHECK_STR(d.range_label, "2mF");
    CHECK(near(d.value, 4.297e-4));
    CHECK_STR(dec(F_MF_R7).range_label, "2mF");
    d = dec(F_UF);
    CHECK_STR(d.unit, "uF");
    CHECK_STR(d.range_label, "2uF");
    CHECK(near(d.value, 1.234e-6));
    d = dec(F_CAP_NOUNIT);
    CHECK(!d.valid);
    CHECK_STR(d.unit, "?");

    d = dec(F_FN9);
    CHECK(d.func == METER_FUNC_COUNT && !d.valid);
    CHECK_STR(d.unit, "uA");
    CHECK_STR(d.range_label, "");
    d = dec(F_CHIPFLAG);
    CHECK(d.func == METER_DCV && d.chip_flag && !d.valid);
}

static void test_tables(void) {
    char b[16];
    meterfmt_lcd_label("20M\xCE\xA9", b, sizeof b);
    CHECK_STR(b, "20MOHM");
    CHECK(meterfmt_range_label(METER_OHM, 7) == NULL);
    CHECK_STR(meterfmt_range_label(METER_ACMV, 3), "200mV");
}

static void test_numbers(void) {
    char b[24];
    meterfmt_fixed(b, sizeof b, -2.948, 3);
    CHECK_STR(b, "-2.948");
    meterfmt_fixed(b, sizeof b, 0.00012, 4);
    CHECK_STR(b, "0.0001");
    meterfmt_fixed(b, sizeof b, -0.00001, 4);
    CHECK_STR(b, "0.0000");
    meterfmt_fixed(b, sizeof b, 12.5, 0);
    CHECK_STR(b, "13");
    meterfmt_fixed(b, 4, 123.456, 2);  // cut to fit
    CHECK_STR(b, "123");
    meterfmt_eng(b, sizeof b, 986.7, BASE_OHM);
    CHECK_STR(b, "986.7OHM");
    meterfmt_eng(b, sizeof b, 1234.5, BASE_OHM);
    CHECK_STR(b, "1.235kOHM");
    meterfmt_eng(b, sizeof b, -0.02, BASE_V);
    CHECK_STR(b, "-20.00mV");
    meterfmt_eng(b, sizeof b, 4.297e-4, BASE_F);
    CHECK_STR(b, "429.7uF");
    meterfmt_eng(b, sizeof b, 0.99999, BASE_V);
    CHECK_STR(b, "1.000V");
    meterfmt_eng(b, sizeof b, 0, BASE_A);
    CHECK_STR(b, "0.000A");
    meterfmt_eng(b, sizeof b, nan(""), BASE_A);
    CHECK_STR(b, "----");
    meterfmt_eng(b, sizeof b, 2e7, BASE_OHM);
    CHECK_STR(b, "20.00MOHM");
}

// dBm (OpenOSC d733ac4): across 50 ohm 0.2236 V is 0 dBm, 1 V +13.01, 1 mV -46.99; across 600 ohm 0.7746 V is 0 dBm
// (0 dBu), 1 V +2.22. AC V and AC mV only; the reference is Settings > Meter > dBm's (0: off)
static void test_dbm(void) {
    float d = 99;
    CHECK(meterfmt_dbm(METER_ACV, 0.2236068, 50, &d) && fabsf(d) < 0.001f);
    CHECK(meterfmt_dbm(METER_ACV, 1.0, 50, &d) && fabsf(d - 13.0103f) < 0.001f);
    CHECK(meterfmt_dbm(METER_ACMV, 0.001, 50, &d) && fabsf(d + 46.9897f) < 0.001f);
    CHECK(meterfmt_dbm(METER_ACV, 750.0, 50, &d) && fabsf(d - 70.5115f) < 0.001f);
    CHECK(meterfmt_dbm(METER_ACMV, 1e-5, 50, &d) && fabsf(d + 86.9897f) < 0.001f);
    CHECK(meterfmt_dbm(METER_ACV, 0.7745967, 600, &d) && fabsf(d) < 0.001f);
    CHECK(meterfmt_dbm(METER_ACV, 1.0, 600, &d) && fabsf(d - 2.2185f) < 0.001f);
    CHECK(meterfmt_dbm_ohms(0) == 0 && meterfmt_dbm_ohms(1) == 50 && meterfmt_dbm_ohms(2) == 600);
    CHECK(meterfmt_dbm_ohms(METER_DBM_REFS) == 0);
    d = 99;
    CHECK(!meterfmt_dbm(METER_ACV, 1.0, 0, &d) && d == 99);
    CHECK(!meterfmt_dbm(METER_DCV, 1.0, 50, &d) && d == 99);
    CHECK(!meterfmt_dbm(METER_FREQ, 1000.0, 50, &d));
    CHECK(!meterfmt_dbm(METER_ACA, 1.0, 50, &d));
    CHECK(!meterfmt_dbm(METER_ACV, 0.0, 50, &d));
    CHECK(!meterfmt_dbm(METER_ACV, -1.0, 50, &d));
    CHECK(!meterfmt_dbm(METER_ACV, nan(""), 50, &d));
    CHECK(!meterfmt_dbm(METER_ACV, INFINITY, 50, &d) && d == 99);
}

static void feed(struct meter_session *s, const uint8_t *raw) {
    struct meter_decoded d = dec(raw);
    meterfmt_session_feed(s, &d);
}

static void test_jack(void) {
    CHECK_STR(meterfmt_jack(METER_DCA), "A jack");
    CHECK_STR(meterfmt_jack(METER_ACA), "A jack");
    CHECK_STR(meterfmt_jack(METER_DCMA), "mA jack");
    CHECK_STR(meterfmt_jack(METER_ACMA), "mA jack");
    for (int f = 0; f < METER_FUNC_COUNT; f++) CHECK((meterfmt_jack((enum meter_func)f) != 0) == meterfmt_is_current((enum meter_func)f));
    CHECK(meterfmt_has_ranges(METER_DCV) && meterfmt_has_ranges(METER_OHM));
    CHECK(!meterfmt_has_ranges(METER_CAP));  // U15 ignores 0x03 there
    CHECK(!meterfmt_has_ranges(METER_DIODE) && !meterfmt_has_ranges(METER_CONT) && !meterfmt_has_ranges(METER_DCA) && !meterfmt_has_ranges(METER_FREQ));
}

// The voltage warning (OpenOSC #327's rule): from the threshold either sign, cleared below 95 % of it; OL in V or mV, never
// in the diode test; a frame without a reading keeps the state; never current or Hz
static void test_hazard(void) {
    const unsigned dc = 48, ac = METER_HV_AC;  // DC set to 48 V (the default is 60)
    struct meter_decoded d = {.valid = true, .func = METER_DCV, .value = 47.99};
    CHECK(!meterfmt_hazard(&d, false, dc, ac));
    d.value = -48.0;
    CHECK(meterfmt_hazard(&d, false, dc, ac));
    d.value = 45.7;  // over 95 % of 48 V (45.6): stays on, but does not start
    CHECK(meterfmt_hazard(&d, true, dc, ac) && !meterfmt_hazard(&d, false, dc, ac));
    d.value = 45.5;
    CHECK(!meterfmt_hazard(&d, true, dc, ac));
    d.value = 59.0;  // a threshold of 60 V
    CHECK(!meterfmt_hazard(&d, false, 60, ac) && meterfmt_hazard(&d, false, 10, ac));
    d.func = METER_ACV, d.ac = true, d.value = 29.9;
    CHECK(!meterfmt_hazard(&d, false, dc, ac));
    d.value = 30.0;
    CHECK(meterfmt_hazard(&d, false, dc, ac) && !meterfmt_hazard(&d, false, dc, 31));
    d.freq = true;  // the frequency shown in AC V: hertz, no voltage
    CHECK(!meterfmt_hazard(&d, true, dc, ac));
    d.freq = false, d.func = METER_ACA, d.value = 50.0;
    CHECK(!meterfmt_hazard(&d, true, dc, ac));
    d.func = METER_DCV, d.ac = false, d.ol = true, d.value = 0, d.autorange = false;
    CHECK(meterfmt_hazard(&d, false, dc, ac));  // OL: the voltage unknown, on any range
    d.func = METER_DCMV;
    CHECK(meterfmt_hazard(&d, false, dc, ac));
    d.func = METER_DIODE;  // an open diode test: OL, but only the test's own few volts
    CHECK(!meterfmt_hazard(&d, true, dc, ac));
    d.ol = false, d.value = 2.9;  // and its reading, even against a 1 V threshold
    CHECK(!meterfmt_hazard(&d, true, 1, 1));
    d.ol = true, d.func = METER_DCMV;
    d.valid = false;  // a blank frame (a range change): the state kept
    CHECK(meterfmt_hazard(&d, true, dc, ac) && !meterfmt_hazard(&d, false, dc, ac));
    // over frames: the hold-on only in the same function and threshold; a raise applies at the next reading
    struct meterfmt_hv h = {false, METER_FUNC_COUNT + 1, 0};
    d = (struct meter_decoded){.valid = true, .func = METER_DCV, .value = 50.0};
    CHECK(meterfmt_hv_update(&h, &d, dc, ac));
    d.value = 46.0;  // above 95 % of 48 V: stays
    CHECK(meterfmt_hv_update(&h, &d, dc, ac));
    CHECK(!meterfmt_hv_update(&h, &d, 50, ac));  // raised to 50 V: 46 V is under it, no hold-on
    d.value = 49.0;
    CHECK(meterfmt_hv_update(&h, &d, 48, ac));
    d.func = METER_ACV, d.ac = true, d.value = 29.0;  // another function at 97 % of 30 V: no hold-on from DC
    CHECK(!meterfmt_hv_update(&h, &d, dc, ac));
    d.value = 31.0;
    CHECK(meterfmt_hv_update(&h, &d, dc, ac));
    d.valid = false;  // a blank frame keeps it, even with the threshold raised meanwhile
    CHECK(meterfmt_hv_update(&h, &d, dc, 40));
    d.valid = true, d.value = 31.0;  // the next reading: the raised threshold
    CHECK(!meterfmt_hv_update(&h, &d, dc, 40));
}

// Diode beep (OpenOSC 5fb025e, after its test_dmm_diode_tones): classes in whole mV, two readings to confirm, OL arms
static struct meter_decoded diode_mv(int mv) {
    struct meter_decoded d = {.valid = true, .func = METER_DIODE, .value = mv / 1000.0};
    return d;
}
static struct meter_decoded diode_ol(void) {
    struct meter_decoded d = {.valid = true, .func = METER_DIODE, .ol = true};
    return d;
}
static unsigned diode_tones;
static enum meter_diode_tone diode_last;
static void diode_feed(struct meter_diode *t, struct meter_decoded d, bool applicable) {
    enum meter_diode_tone tone = meterfmt_diode_update(t, &d, applicable);
    if (tone == MD_TONE_NONE) return;
    meterfmt_diode_played(t);
    diode_last = tone;
    diode_tones++;
}
static void diode_twice(struct meter_diode *t, struct meter_decoded d) {
    diode_feed(t, d, true);
    diode_feed(t, d, true);
}

static void test_diode_beep(void) {
    struct meter_decoded d = diode_ol();
    CHECK(meterfmt_diode_class(&d) == MD_OPEN);
    static const struct { int mv; enum meter_diode_class c; } bands[] = {
        {0, MD_SHORT}, {100, MD_SHORT}, {-2, MD_SHORT}, {-3, MD_OTHER}, {101, MD_SCHOTTKY}, {449, MD_SCHOTTKY},
        {450, MD_JUNCTION}, {900, MD_JUNCTION}, {901, MD_OTHER}, {1850, MD_OTHER}, {-600, MD_OTHER},
    };
    for (unsigned i = 0; i < sizeof bands / sizeof bands[0]; i++) {
        d = diode_mv(bands[i].mv);
        CHECK(meterfmt_diode_class(&d) == bands[i].c);
    }
    d = dec(F_DIODE);  // 1.0779 V as U15 sends it: no class
    CHECK(meterfmt_diode_class(&d) == MD_OTHER);
    d = dec(F_DIODE_OL);
    CHECK(meterfmt_diode_class(&d) == MD_OPEN);
    d = diode_mv(612);
    d.valid = false;  // a frame U15 flags
    CHECK(meterfmt_diode_class(&d) == MD_OTHER);
    d = diode_mv(0);
    d.func = METER_CONT;
    CHECK(meterfmt_diode_class(&d) == MD_NONE);

    // One tone per contact after OL; a stable diode or a drift into another band never repeats
    struct meter_diode t;
    meterfmt_diode_reset(&t);
    diode_tones = 0;
    diode_twice(&t, diode_ol());
    diode_feed(&t, diode_mv(612), true);
    CHECK(diode_tones == 0);  // the first reading of a contact waits
    diode_feed(&t, diode_mv(613), true);
    CHECK(diode_tones == 1 && diode_last == MD_TONE_JUNCTION);
    for (int i = 0; i < 10; i++) diode_feed(&t, diode_mv(613), true);
    diode_twice(&t, diode_mv(300));
    CHECK(diode_tones == 1);
    diode_twice(&t, diode_ol());
    diode_twice(&t, diode_mv(300));
    CHECK(diode_tones == 2 && diode_last == MD_TONE_SCHOTTKY);

    // Already on a diode at the start: once; single readings (contact bounce) never count
    meterfmt_diode_reset(&t);
    diode_tones = 0;
    diode_twice(&t, diode_mv(612));
    diode_twice(&t, diode_mv(612));
    CHECK(diode_tones == 1);
    diode_twice(&t, diode_ol());
    diode_feed(&t, diode_mv(612), true);
    diode_feed(&t, diode_mv(1200), true);
    diode_feed(&t, diode_mv(300), true);
    diode_feed(&t, diode_ol(), true);
    diode_feed(&t, diode_mv(0), true);
    CHECK(diode_tones == 1);
    diode_feed(&t, diode_mv(0), true);
    CHECK(diode_tones == 2 && diode_last == MD_TONE_SHORT);
    diode_feed(&t, diode_ol(), true);  // a lone OL within a contact arms nothing
    diode_twice(&t, diode_mv(612));
    CHECK(diode_tones == 2);

    // Not applicable (hold, relative, auto hold) breaks the confirmation without rearming; another function resets
    meterfmt_diode_reset(&t);
    diode_tones = 0;
    diode_feed(&t, diode_mv(612), true);
    diode_feed(&t, diode_mv(612), false);
    diode_feed(&t, diode_mv(612), true);
    CHECK(diode_tones == 0);
    diode_feed(&t, diode_mv(612), true);
    CHECK(diode_tones == 1);
    diode_feed(&t, diode_mv(612), false);
    diode_twice(&t, diode_mv(612));
    CHECK(diode_tones == 1);
    d = diode_mv(612);
    d.func = METER_DCV;
    diode_feed(&t, d, true);
    CHECK(t.armed && t.count == 0);  // a change of function: armed again

    // The held tone: while a confirmed short lasts, released by OL, a not-applicable frame or another band
    meterfmt_diode_reset(&t);
    diode_feed(&t, diode_mv(1), true);
    CHECK(!meterfmt_diode_shorting(&t));
    diode_feed(&t, diode_mv(1), true);
    CHECK(meterfmt_diode_shorting(&t));
    diode_feed(&t, diode_mv(2), true);
    CHECK(meterfmt_diode_shorting(&t));
    diode_feed(&t, diode_ol(), true);
    CHECK(!meterfmt_diode_shorting(&t));
    diode_twice(&t, diode_mv(1));
    diode_feed(&t, diode_mv(1), false);
    CHECK(!meterfmt_diode_shorting(&t));
    diode_twice(&t, diode_mv(1));
    CHECK(meterfmt_diode_shorting(&t));
    diode_feed(&t, diode_mv(612), true);
    CHECK(!meterfmt_diode_shorting(&t));
}

static void test_session(void) {
    struct meter_session s;
    meterfmt_session_reset(&s, METER_FUNC_COUNT);
    CHECK(!s.have);
    CHECK(!meterfmt_session_rel(&s, true));  // nothing to be relative to
    feed(&s, F_DCV_2948);
    CHECK(s.have && s.func == METER_DCV && s.n == 1);
    CHECK_STR(s.text, "2.948");
    feed(&s, F_DCV_M2948);
    feed(&s, F_DCV_0001);
    CHECK(s.n == 3 && near(s.min, -2.948) && near(s.max, 2.948) && near(meterfmt_session_avg(&s), 1e-4 / 3));
    CHECK(near(s.shown, 1e-4));
    feed(&s, F_CHIPFLAG);  // not shown, as stock (080199CC)
    CHECK(s.n == 3);
    CHECK_STR(s.text, "0.0001");

    meterfmt_session_hold(&s, true);
    feed(&s, F_DCV_2948);
    CHECK_STR(s.text, "0.0001");
    CHECK(s.n == 3 && near(s.shown, 1e-4));
    meterfmt_session_hold(&s, false);
    feed(&s, F_DCV_2948);
    CHECK_STR(s.text, "2.948");

    CHECK(meterfmt_session_rel(&s, true));
    CHECK(s.n == 0 && s.rel);
    CHECK_STR(s.text, "0.000");
    feed(&s, F_DCV_0001);  // 0.0001 - 2.948, shown at the frame's 4 decimals
    CHECK_STR(s.text, "-2.9479");
    CHECK(near(s.shown, 1e-4 - 2.948));
    CHECK(s.n == 1 && near(s.min, 1e-4 - 2.948));
    CHECK(meterfmt_session_rel(&s, false));
    CHECK_STR(s.text, "0.0001");

    feed(&s, F_ACV_0064);  // another function: a new session
    CHECK(s.func == METER_ACV && s.n == 1 && !s.rel && !s.hold);

    meterfmt_session_reset(&s, METER_FUNC_COUNT);
    feed(&s, F_OHM_OL);
    CHECK(s.ol && s.n == 0);
    CHECK_STR(s.text, "OL");
    CHECK(!meterfmt_session_rel(&s, true));
    feed(&s, F_KOHM);
    CHECK(s.n == 1 && near(s.shown, 986.7));
    meterfmt_session_clear_stats(&s);
    CHECK(s.n == 0 && isnan(meterfmt_session_avg(&s)));

    meterfmt_session_reset(&s, METER_FUNC_COUNT);
    feed(&s, F_DIODE_OL);
    CHECK(s.ol);
    meterfmt_session_reset(&s, METER_FUNC_COUNT);
    uint8_t vol[METER_FRAME_LEN];
    memcpy(vol, F_DCV_2948, sizeof vol);
    vol[1] = vol[2] = 0xFF;
    feed(&s, vol);
    CHECK(s.ol);
}

static void test_freq(void) {
    struct meter_decoded d = dec(F_HZ_50);
    CHECK(d.func == METER_FREQ && d.freq && d.valid && d.ac && !d.ol && d.autorange);
    CHECK_STR(d.text, "49.97");
    CHECK_STR(d.unit, "Hz");
    CHECK_STR(d.range_label, "");
    CHECK(near(d.value, 49.97));
    d = dec(F_HZ_2K);
    CHECK(d.func == METER_FREQ && d.valid);
    CHECK_STR(d.text, "1.9997");
    CHECK_STR(d.unit, "kHz");
    CHECK(near(d.value, 1999.7));
    d = dec(F_HZ_1M5);
    CHECK_STR(d.text, "1.4998");
    CHECK_STR(d.unit, "MHz");
    CHECK(near(d.value, 1499800));
    d = dec(F_HZ_OL);
    CHECK(d.func == METER_FREQ && d.ol && d.valid);
    CHECK_STR(d.text, "OL");

    // Only volts frames carry it: the same bit elsewhere is not a frequency, and AC V frames are unchanged
    CHECK(meterfmt_frame_is_freq(F_HZ_50) && !meterfmt_frame_is_freq(F_ACV_0064) && !meterfmt_frame_is_freq(F_DCV_2948));
    CHECK(meterfmt_frame_sub(F_HZ_50) == 1 && meterfmt_frame_func(F_HZ_50) == METER_FREQ);
    uint8_t other[METER_FRAME_LEN];
    memcpy(other, F_HZ_50, sizeof other);
    other[0] = 0x10;  // millivolts function with the bit set
    CHECK(!meterfmt_frame_is_freq(other) && !dec(other).freq && dec(other).unit[0] != 'H');
    memcpy(other, F_OHM_OL, sizeof other);
    other[4] |= 0x04;
    CHECK(!dec(other).freq && dec(other).func == METER_OHM);

    CHECK_STR(meterfmt_func_name(METER_FREQ), "AC Hz");
    CHECK(meterfmt_func_base(METER_FREQ) == BASE_HZ && meterfmt_func_fn(METER_FREQ) == 0x3);
    CHECK(!meterfmt_is_current(METER_FREQ));
    CHECK(meterfmt_range_label(METER_FREQ, 0) == NULL);
    char b[24];
    meterfmt_eng(b, sizeof b, 1499800, BASE_HZ);
    CHECK_STR(b, "1.500MHz");
    meterfmt_eng(b, sizeof b, 49.97, BASE_HZ);
    CHECK_STR(b, "49.97Hz");

    // A session follows the function: V and Hz readings never share statistics
    struct meter_session s;
    meterfmt_session_reset(&s, METER_FUNC_COUNT);
    feed(&s, F_ACV_0064);
    feed(&s, F_HZ_50);
    CHECK(s.func == METER_FREQ && s.n == 1 && near(s.min, 49.97) && near(s.max, 49.97));
    CHECK_STR(s.text, "49.97");
    feed(&s, F_HZ_2K);
    CHECK(s.n == 2 && near(s.max, 1999.7));
    CHECK(near(s.shown, 1999.7));
    feed(&s, F_ACV_0064);
    CHECK(s.func == METER_ACV && s.n == 1);
    meterfmt_session_reset(&s, METER_FUNC_COUNT);
    feed(&s, F_HZ_OL);
    CHECK(s.ol && s.n == 0);
}

// --- fake meter.c and board --------------------------------------------------------------------------------

static enum meter_func target = METER_DCV;
static uint8_t frame[METER_FRAME_LEN];
static bool have_frame;
static uint32_t frame_seq;
static const uint8_t *pending;  // the frame meter_poll() delivers next (READ?)
static enum meter_link link_state = METER_LINK_OK;
static struct meter_session session;
static char last_action[32];
static int seek_range = -1;
static uint32_t now_ms;

static void action(const char *s) { snprintf(last_action, sizeof last_action, "%s", s); }

static bool off_screen;  // meter.c refuses changes off the meter screen
static unsigned selects;
bool meter_select(enum meter_func f, bool allow_current) {
    if (off_screen) return false;
    selects++;
    if (meterfmt_is_current(f) && !allow_current) return false;
    target = f;
    seek_range = -1;
    snprintf(last_action, sizeof last_action, "select %s", meterfmt_func_name(f));
    return true;
}
bool meter_autorange(void) {
    if (off_screen) return false;
    action("auto");
    return true;
}
bool meter_manual(void) {
    action("manual");
    return true;
}
bool meter_seek_range(uint8_t range) {
    if (off_screen) return false;
    seek_range = range;
    action("seek");
    return true;
}
bool meter_latest(struct meter_reading *r) {
    if (!have_frame) return false;
    memcpy(r->raw, frame, sizeof frame);
    r->seq = frame_seq;
    meterfmt_decode(r->raw, &r->d);
    return true;
}
void meter_session(struct meter_session *s) { *s = session; }
void meter_hold(bool on) { meterfmt_session_hold(&session, on); }
bool meter_rel(bool on) { return meterfmt_session_rel(&session, on); }
void meter_clear_stats(void) { meterfmt_session_clear_stats(&session); }
void meter_autohold(bool on) { meterfmt_session_autohold(&session, on); }
enum meter_link meter_link(void) { return link_state; }
bool meter_freq_enabled(void) { return true; }
static uint8_t trend_span = METER_SPAN_DEFAULT;
uint8_t meter_ui_trend_span(void) { return trend_span; }
void meter_ui_set_trend_span(uint8_t span) { trend_span = span; }
static bool trend_shown, debug_line;
bool meter_ui_trend_shown(void) { return trend_shown; }
void meter_ui_show_trend(bool on) { trend_shown = on; }
bool meter_ui_debug(void) { return debug_line; }
void meter_ui_set_debug(bool on) { debug_line = on; }
enum meter_func meter_target(void) { return target; }
static bool loop_view;  // meter_ui.c's loop view: on only with mA DC the target
bool meter_ui_loop(void) { return loop_view && target == METER_DCMA; }
void meter_ui_set_loop(bool on) { loop_view = on && target == METER_DCMA; }
static bool battery_view;
bool meter_ui_set_battery(bool on) { battery_view = on && target == METER_DCV; return !on || battery_view; }
static int32_t clamp;  // meter_ui.c's current clamp: its factor, 0 off
int32_t meter_ui_clamp_in(enum meter_func f) { return clamp && meterclamp_takes(f) ? clamp : 0; }
int32_t meter_ui_session(struct meter_session *s) {
    meter_session(s);
    int32_t k = meter_ui_clamp_in(s->func);
    if (k) meterclamp_session(s, k);
    return k;
}
uint32_t board_millis(void) { return now_ms += 100; }
void board_watchdog_feed(void) {}


static void receive(const uint8_t *raw) {
    memcpy(frame, raw, sizeof frame);
    have_frame = true;
    frame_seq++;
    struct meter_decoded d = dec(raw);
    meterfmt_session_feed(&session, &d);
}

void meter_poll(void) {
    if (!pending) return;
    receive(pending);
    pending = NULL;
}

// --- SCPI ----------------------------------------------------------------------------------------------------

static char buf[512];
static scpi_out_t out = {.buf = buf, .cap = sizeof buf};
static char reply[600];

static const char *run(const char *line) {
    static char lb[SCPI_LINE_MAX + 1];  // scpi_execute parses in place
    size_t n = strlen(line);
    reply[0] = 0;
    if (n >= sizeof lb) return reply;
    memcpy(lb, line, n + 1);
    if (scpi_execute(lb, n, &out)) {
        memcpy(reply, out.buf, out.len);
        reply[out.len] = 0;
    }
    return reply;
}

#define EXPECT(line, want) CHECK_STR(run(line), want)
#define EXPECT_ERR(line, code)                    \
    do {                                          \
        run("*CLS");                              \
        run(line);                                \
        CHECK(scpi_error_pop() == (code));        \
    } while (0)
#define EXPECT_PREFIX(line, want) CHECK(strncmp(run(line), (want), strlen(want)) == 0 || (printf("  got %s", reply), 0))

// The thermocouple was removed (owner, 2026-12-01): its commands are unknown headers now
static void test_scpi_temp(void) {
    EXPECT_ERR("CONF:TEMP", SCPI_ERR_UNDEFINED_HEADER);
    EXPECT_ERR("SYST:DMM:TEMP:TYPE?", SCPI_ERR_UNDEFINED_HEADER);
    EXPECT_ERR(":DEBug:TEMP?", SCPI_ERR_UNDEFINED_HEADER);
}

// One line on a meter in FROM, on or off its screen: the reply, then the error, target, action, range and loop view
static const char *trace(const char *prefix, const char *line, enum meter_func from, bool off) {
    static char got[2][700];
    static unsigned k;
    char full[64];
    target = from;
    loop_view = false;
    seek_range = -1;
    action("");
    off_screen = off;
    run("*CLS");
    snprintf(full, sizeof full, "%s%s", prefix, line);
    char *g = got[k ^= 1U];
    int n = snprintf(g, sizeof got[0], "%s", run(full));
    snprintf(g + n, sizeof got[0] - (size_t)n, " err %d target %d %s range %d loop %d", scpi_error_pop(), target, last_action,
             seek_range, loop_view);
    off_screen = false;
    return g;
}

// OpenOSC's DMM:<command>: each does and answers what the command without it does, refusals too, whatever the function
// and off the meter's screen; current only by the commands that name it
static void test_dmm_prefix(void) {
    static const char *const lines[] = {
        "CONF:VOLT:DC", "CONF:VOLT:AC", "CONF:MVOL:DC", "CONF:MVOL:AC", "CONF:RES", "CONF:CONT", "CONF:DIOD", "CONF:CAP",
        "CONF:VOLT:DC 1", "CONF:TEMP", "CONF:VOLT", "FUNC?", "FUNC", "AUTO", "AUTO ON", "AUTO OFF", "AUTO maybe", "AUTO?",
        "AUT", "RANGe 1", "RANG 3", "RANG 9", "RANG", "RANG x", "RANG?", "RATE F", "RATE S", "MEAS?", "MEAS1?", "MEAS2?",
        "FETC?", "READ?", "BOGUS", "BOGUS?",
        "CONF:CURR:DC", "CONF:CURR:AC", "CONF:MCUR:DC", "CONF:MCUR:AC", "CONF:LOOP"};  // the last five name current
    static const enum meter_func from[] = {METER_DCV, METER_ACV, METER_DCMV, METER_OHM, METER_DIODE, METER_DCA, METER_DCMA};
    unsigned n = sizeof lines / sizeof lines[0];
    for (unsigned i = 0; i < n; i++) {
        for (unsigned f = 0; f < 2 * sizeof from / sizeof from[0]; f++) {
            const char *plain = trace("", lines[i], from[f / 2], f & 1);
            CHECK_STR(trace("DMM:", lines[i], from[f / 2], f & 1), plain);
            CHECK_STR(trace(":dmm:", lines[i], from[f / 2], f & 1), plain);
            if (f & 1) CHECK(target == from[f / 2]);  // refused off the screen, current above all
            else if (i < n - 5) CHECK(!meterfmt_is_current(target) || target == from[f / 2]);
        }
    }
    CHECK(strstr(trace("DMM:", "CONF:CURR:DC", METER_DCV, false), "err 0") && target == METER_DCA);
    CHECK(strstr(trace("DMM:", "CONF:CURR:DC", METER_DCV, true), "err -221") && target == METER_DCV);

    // What the panel sends to read the meter's setting (its readDmmCfg) changes nothing: FUNC2 has no such form
    target = METER_ACV;
    unsigned was = selects;
    EXPECT_ERR("DMM:FUNC2 FREQ", SCPI_ERR_UNDEFINED_HEADER);
    EXPECT_ERR("DMM:FUNC2?", SCPI_ERR_UNDEFINED_HEADER);
    EXPECT("DMM:FUNC?", "\"VOLT AC\"\n");
    CHECK(target == METER_ACV && selects == was);
    // Neither has what isn't the meter's or is SYST:DMM's, nor a prefix alone or twice
    static const char *const none[] = {"DMM:SYST:DMM:HOLD ON", "DMM:SYST:DMM:RES?", "DMM:", "DMM:?", "DMM", "DMM::AUTO",
                                       "DMM:DMM:AUTO", "DMMX:AUTO", "SYST:DMM:AUTO", "DMM:*CLS", "DMM:SYST:ERR?"};
    for (unsigned i = 0; i < sizeof none / sizeof none[0]; i++) EXPECT_ERR(none[i], SCPI_ERR_UNDEFINED_HEADER);
    CHECK(!session.hold);
    // On one line with others, each from the root
    EXPECT("DMM:FUNC?;FUNC?;:DMM:FUNC?", "\"VOLT AC\";\"VOLT AC\";\"VOLT AC\"\n");
    EXPECT_ERR("SYST:DMM:TEMP:TYPE K", SCPI_ERR_UNDEFINED_HEADER);  // no thermocouple here: OpenOSC's three stay unknown
    EXPECT_ERR("SYST:DMM:TEMP:CJUN?", SCPI_ERR_UNDEFINED_HEADER);
    EXPECT_ERR("SYST:DMM:TEMP:UNIT?", SCPI_ERR_UNDEFINED_HEADER);
}

// The panel's funcFromDevice (src/io/dmm.ts): FUNC?'s name is the mV or mA function where every range is under 1
static bool panel_small(void) {
    const char *r = run("SYST:DMM:RANG:LIST?");
    double most = 0;
    int n = 0;
    for (const char *c = strchr(r, ','); c; c = strchr(c + 1, ','), n++) most = fmax(most, atof(c + 1));
    return n && most < 1;
}

static void test_range_list(void) {
    static const struct {
        enum meter_func f;
        const char *list;
        bool small;
    } t[] = {{METER_DCMV, "1,2.000000e-01\n", true}, {METER_ACMV, "1,2.000000e-01\n", true},
             {METER_DCMA, "1,2.000000e-01\n", true}, {METER_ACMA, "1,2.000000e-01\n", true},
             {METER_DCA, "1,1.000000e+01\n", false}, {METER_ACA, "1,1.000000e+01\n", false},
             {METER_ACV, "5,2.000000e-01,2.000000e+00,2.000000e+01,2.000000e+02,7.500000e+02\n", false},
             {METER_CONT, "0\n", false}, {METER_FREQ, "0\n", false}};
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        target = t[i].f;
        EXPECT("SYST:DMM:RANG:LIST?", t[i].list);
        CHECK(panel_small() == t[i].small);
    }
    // the range in force is an index into that list: U15's own number for 10 A is 1
    target = METER_DCA;
    receive(F_DCA_0);
    EXPECT("RANG?", "1\n");
    EXPECT_PREFIX("SYST:DMM:RES?", "6,0.000000e+00,0,NAN,0,1,");
    target = METER_DCMA;
    receive(F_DCMA_069);
    EXPECT("RANG?", "1\n");
}

static void test_scpi(void) {
    scpi_init("0", "t");
    meter_scpi_register();
    meterfmt_session_reset(&session, METER_FUNC_COUNT);

    EXPECT_ERR("MEAS?", -230);  // no frame yet
    EXPECT("MEAS?", "NAN\n");
    EXPECT_ERR("RANG?", -230);
    EXPECT_PREFIX("SYST:DMM:RES?", "0,NAN,1,NAN,0,0,-1,0,0,0,");
    receive(F_DCV_2948);
    EXPECT("MEAS?", "2.948000e+00\n");
    EXPECT("meas1?", "2.948000e+00\n");
    EXPECT("FETC?", "2.948000e+00\n");
    EXPECT("MEAS2?", "NON\n");
    EXPECT("FUNC?", "\"VOLT\"\n");
    EXPECT("RANG?", "3\n");  // 20 V: the third volts range (200 mV is the first)
    EXPECT_PREFIX("SYST:DMM:RES?", "0,2.948000e+00,0,NAN,0,3,");
    EXPECT("SYST:DMM:RANG:LIST?", "5,2.000000e-01,2.000000e+00,2.000000e+01,2.000000e+02,1.000000e+03\n");
    CHECK(strlen(run("SYST:DMM:PACK?")) == 2 * METER_FRAME_LEN + 1);  // the frame in hex
    // a current clamp: everything in amperes, as OpenOSC (its docs/SCPI_DESKTOP.md "Multimeter current clamp")
    EXPECT_PREFIX("SYST:DMM:STAT?", "1,2.948000e+00,2.948000e+00,2.948000e+00,1,");
    clamp = 10000;  // 100 mV/A
    EXPECT("MEAS?", "2.948000e+01\n");
    EXPECT("FUNC?", "\"CURR\"\n");
    EXPECT("RANG?", "3\n");
    EXPECT_PREFIX("SYST:DMM:RES?", "6,2.948000e+01,0,NAN,0,3,");
    EXPECT_PREFIX("SYST:DMM:STAT?", "1,2.948000e+01,2.948000e+01,2.948000e+01,2,");
    EXPECT("SYST:DMM:RANG:LIST?", "5,2.000000e+00,2.000000e+01,2.000000e+02,2.000000e+03,1.000000e+04\n");
    target = METER_ACMV;
    EXPECT("FUNC?", "\"CURR AC\"\n");
    EXPECT("SYST:DMM:RANG:LIST?", "1,2.000000e+00\n");
    target = METER_OHM;  // no other function takes it
    EXPECT("FUNC?", "\"RES\"\n");
    target = METER_DCV;
    clamp = 0;
    EXPECT("MEAS?", "2.948000e+00\n");
    link_state = METER_LINK_STALLED;
    EXPECT_ERR("MEAS?", -230);
    EXPECT_PREFIX("SYST:DMM:RES?", "0,NAN,7,");
    link_state = METER_LINK_OK;

    // READ? waits for the next frame, up to 2 s
    pending = F_DCV_M2948;
    EXPECT("READ?", "-2.948000e+00\n");
    EXPECT_ERR("READ?", -230);  // nothing new within 2 s

    // functions: OpenOSC's CONF forms, current included (an explicit request, owner 2026-11-29)
    EXPECT_ERR("CONF:CURR:DC", 0);
    CHECK(target == METER_DCA);
    EXPECT("FUNC?", "\"CURR\"\n");
    EXPECT_ERR("CONF:MCUR:AC", 0);
    CHECK(target == METER_ACMA);
    EXPECT("FUNC?", "\"CURR AC\"\n");
    EXPECT_ERR("RANG 1", -221);  // current ranges are the functions
    // the 4-20 mA loop (OpenOSC b8a6df53): mA DC with its view, FUNC? LOOP, SYST:DMM:RES? function 14
    EXPECT_ERR("CONF:LOOP", 0);
    CHECK(target == METER_DCMA && meter_ui_loop());
    EXPECT("FUNC?", "\"LOOP\"\n");
    EXPECT_ERR("CONF:MCUR:DC", 0);  // mA DC's own view, no switch
    CHECK(target == METER_DCMA && !meter_ui_loop());
    EXPECT("FUNC?", "\"CURR\"\n");
    EXPECT_ERR("CONF:LOOP 1", SCPI_ERR_PARAM_NOT_ALLOWED);
    EXPECT_ERR("CONF:VOLT:AC", 0);
    CHECK(target == METER_ACV);
    EXPECT("FUNC?", "\"VOLT AC\"\n");
    EXPECT_ERR("CONF:VOLT:AC 2", SCPI_ERR_PARAM_NOT_ALLOWED);
    EXPECT_ERR("FUNC2 FREQ", 0);
    CHECK(target == METER_FREQ);
    EXPECT("FUNC2?", "\"FREQ\"\n");
    EXPECT("FUNC?", "\"VOLT AC\"\n");
    receive(F_HZ_50);
    EXPECT("MEAS2?", "4.997000e+01\n");
    EXPECT_ERR("MEAS?", -230);  // the volts are not read meanwhile
    EXPECT_PREFIX("SYST:DMM:RES?", "1,NAN,0,4.997000e+01,5,");
    EXPECT_ERR("FUNC2 NONE", 0);
    CHECK(target == METER_ACV);
    EXPECT("FUNC2?", "\"NONe\"\n");
    EXPECT_ERR("CONF:MVOL:DC", 0);
    CHECK(target == METER_DCMV);
    EXPECT("FUNC?", "\"VOLT\"\n");
    EXPECT_ERR("FUNC2 FREQ", -221);  // AC volts only

    // ranges: 1-based in the function's table; in volts 1 is the mV range
    EXPECT_ERR("RANG 3", 0);
    CHECK(target == METER_DCV && seek_range == 2);
    EXPECT_ERR("RANG 1", 0);
    CHECK(target == METER_DCMV);
    EXPECT_ERR("RANG 5", 0);
    CHECK(target == METER_DCV && seek_range == 4);
    EXPECT_ERR("RANG 6", -222);
    EXPECT_ERR("RANG 0", -222);
    EXPECT_ERR("RANG", SCPI_ERR_MISSING_PARAM);
    EXPECT_ERR("RANG x", SCPI_ERR_DATA_TYPE);
    EXPECT_ERR("AUTO", 0);
    CHECK_STR(last_action, "auto");
    EXPECT_ERR("AUTO OFF", 0);
    CHECK_STR(last_action, "manual");
    EXPECT_ERR("AUTO ON", 0);
    CHECK_STR(last_action, "auto");
    EXPECT_ERR("AUTO maybe", SCPI_ERR_DATA_TYPE);
    EXPECT_ERR("RATE F", 0);
    EXPECT_ERR("RATE S", SCPI_ERR_ILLEGAL_VALUE);

    EXPECT_ERR("CONF:RES", 0);
    CHECK(target == METER_OHM);
    receive(F_OHM_OL);
    EXPECT("FUNC?", "\"RES\"\n");
    EXPECT("MEAS?", "1E+9\n");
    EXPECT_PREFIX("SYST:DMM:RES?", "2,NAN,6,");
    EXPECT_PREFIX("SYST:DMM:RANG:LIST?", "7,2.000000e+02,2.000000e+03,");
    EXPECT_ERR("RANG 2", 0);
    CHECK(target == METER_OHM && seek_range == 1);
    receive(F_KOHM);
    EXPECT("MEAS?", "9.867000e+02\n");

    EXPECT_ERR("CONF:DIOD", 0);
    CHECK(target == METER_DIODE);
    receive(F_DIODE);
    EXPECT("FUNC?", "\"DIOD\"\n");
    EXPECT("MEAS?", "1.077900e+00\n");
    EXPECT_ERR("AUTO", -221);
    EXPECT("SYST:DMM:RANG:LIST?", "0\n");
    EXPECT_ERR("CONF:CONT", 0);
    CHECK(target == METER_CONT);
    EXPECT_ERR("CONF:CAP", 0);
    CHECK(target == METER_CAP);
    receive(F_MF);
    EXPECT("FUNC?", "\"CAP\"\n");
    seek_range = -1;
    EXPECT_ERR("RANG 2", -221);  // at once: always in autorange
    CHECK(seek_range == -1);
    EXPECT_ERR("AUTO OFF", -221);
    EXPECT_ERR("AUTO ON", 0);
    EXPECT("SYST:DMM:RANG:LIST?", "0\n");
    EXPECT("MEAS?", "4.297000e-04\n");

    // hold and relative, MCU-side
    EXPECT("SYST:DMM:HOLD?", "0\n");
    EXPECT_ERR("SYST:DMM:HOLD ON", 0);
    EXPECT("SYST:DMM:HOLD?", "1\n");
    receive(F_UF);
    EXPECT("MEAS?", "4.297000e-04\n");
    EXPECT_ERR("READ?", -221);  // held: no new reading to wait for
    EXPECT_ERR("SYST:DMM:HOLD 0", 0);
    receive(F_UF);
    EXPECT("MEAS?", "1.234000e-06\n");
    EXPECT("SYST:DMM:REL?", "0\n");
    EXPECT_ERR("SYST:DMM:REL ON", 0);
    EXPECT("SYST:DMM:REL?", "1\n");
    EXPECT("MEAS?", "0.000000e+00\n");
    EXPECT_ERR("SYST:DMM:REL OFF", 0);
    receive(F_CAP_OL);
    EXPECT_ERR("SYST:DMM:REL ON", -221);  // nothing to be relative to

    // hold modes: MANual and AUTO (ours: the settled hold); DELayed and STABle are OpenOSC's, not built
    EXPECT("SYST:DMM:HOLD:MODE?", "MAN\n");
    EXPECT_ERR("SYST:DMM:HOLD:MODE AUTO", 0);
    EXPECT("SYST:DMM:HOLD:MODE?", "AUTO\n");
    EXPECT_ERR("SYST:DMM:HOLD:MODE DEL", -221);
    EXPECT_ERR("SYST:DMM:HOLD:MODE x", SCPI_ERR_ILLEGAL_VALUE);
    EXPECT_ERR("SYST:DMM:HOLD:MODE MAN", 0);
    EXPECT("SYST:DMM:HOLD:MODE?", "MAN\n");

    // the trend's span in seconds (ours)
    EXPECT("SYST:DMM:TREN:SPAN?", "60\n");
    EXPECT_ERR("SYST:DMM:TREN:SPAN 10", 0);
    CHECK(trend_span == METER_SPAN_10S);
    EXPECT_ERR("SYST:DMM:TREN:SPAN 30", -222);
    EXPECT_ERR("SYST:DMM:TREN:DISP ON", 0);
    CHECK(trend_shown);
    EXPECT("SYST:DMM:TREN:DISP?", "1\n");
    EXPECT_ERR("SYST:DMM:DEB 1", 0);
    CHECK(debug_line);
    EXPECT_ERR("SYST:DMM:DEB MAYBE", -224);
    EXPECT("SYST:DMM:DEB?", "1\n");
    EXPECT_ERR("SYST:DMM:TREN:SPAN 60", 0);

    // statistics: count,min,max,average,quantity,sequence
    target = METER_DCV;
    meterfmt_session_reset(&session, METER_FUNC_COUNT);
    receive(F_DCV_2948);
    receive(F_DCV_M2948);
    EXPECT_PREFIX("SYST:DMM:STAT?", "2,-2.948000e+00,2.948000e+00,0.000000e+00,1,");
    EXPECT_ERR("SYST:DMM:STAT:RES", 0);
    EXPECT_PREFIX("SYST:DMM:STAT?", "0,NAN,NAN,NAN,1,");

    // current, once entered
    target = METER_DCMA;
    receive(F_DCMA_069);
    EXPECT("MEAS?", "6.900000e-04\n");
    EXPECT_PREFIX("SYST:DMM:RES?", "10,6.900000e-04,0,");
    target = METER_DCMV;
    receive(F_DCMV_012);
    EXPECT("MEAS?", "1.200000e-04\n");  // mV in volts
    EXPECT("RANG?", "1\n");
    EXPECT(":DMM:MEAS?", "1.200000e-04\n");  // OpenOSC's DMM: prefix
    EXPECT(":DMM:CONF:VOLT DC", "");  // Owon's own forms are gone
    CHECK(target == METER_DCMV);
    test_dmm_prefix();
    test_range_list();
    test_scpi_temp();
}

static void test_temp_func(void) {
    // U15's DC mV frames are DC mV: the thermocouple function is only ever the target, never what a frame decodes to
    CHECK(meterfmt_frame_func(F_DCMV_012) == METER_DCMV && dec(F_DCMV_012).func == METER_DCMV);
}

// U15 changing range by itself: the first frame at the new range is left out (OpenOSC #151), judged on the frame before
static void test_rangewatch(void) {
    // A 2.2 -> 4.5 V ramp across the 2 V / 20 V ranges: the frame after the change shows the old digits at the new scale
    static const uint8_t r2_2200[] = FRAME(0x32, 0x08, 0x98, 0x14, 0x01, 0x20, 0x00);  // 2.200 V
    static const uint8_t r2_2300[] = FRAME(0x32, 0x08, 0xFC, 0x14, 0x01, 0x20, 0x00);  // 2.300 V
    static const uint8_t r3_false[] = FRAME(0x33, 0x08, 0xFC, 0x24, 0x01, 0x20, 0x00);  // 23.00 V: the old digits, new scale
    static const uint8_t r3_2310[] = FRAME(0x33, 0x00, 0xE7, 0x24, 0x01, 0x00, 0x00);   // 2.31 V; flags differ (MANUAL)
    static const uint8_t r3_450[] = FRAME(0x33, 0x01, 0xC2, 0x24, 0x01, 0x20, 0x00);    // 4.50 V
    static const uint8_t r3_ol[] = FRAME(0x33, 0xFF, 0xFF, 0x24, 0x01, 0x20, 0x00);
    static const uint8_t r4_ol[] = FRAME(0x34, 0xFF, 0xFF, 0x20, 0x01, 0x20, 0x00);
    struct meter_session s;
    struct meter_rangewatch w;
    meterfmt_session_reset(&s, METER_FUNC_COUNT);
    meterfmt_rangewatch_reset(&w);
    int skipped = 0;
    const uint8_t *seq[] = {r2_2200, r2_2200, r2_2300, r3_false, r3_2310, r3_2310, r3_450, r3_450};
    for (unsigned i = 0; i < sizeof seq / sizeof seq[0]; i++) {
        struct meter_decoded d = dec(seq[i]);
        if (meterfmt_rangewatch(&w, &d)) skipped++;
        else meterfmt_session_feed(&s, &d);
    }
    CHECK(skipped == 1);
    CHECK(s.n == 7 && s.max < 5 && near(s.max, 4.5) && near(s.min, 2.2));  // the 23.00 never reached the statistics
    CHECK_STR(s.text, "4.50");
    // The first frame after a reset is taken (no frame before it), whatever its range
    meterfmt_rangewatch_reset(&w);
    struct meter_decoded d3 = dec(r3_450);
    CHECK(!meterfmt_rangewatch(&w, &d3) && !meterfmt_rangewatch(&w, &d3));
    // Same range, same decimals: nothing skipped, an overload included; OL then a number at the next range: skipped once
    struct meter_decoded ol3 = dec(r3_ol), ol4 = dec(r4_ol);
    CHECK(!meterfmt_rangewatch(&w, &ol3) && !meterfmt_rangewatch(&w, &d3));
    CHECK(!meterfmt_rangewatch(&w, &ol3));
    CHECK(meterfmt_rangewatch(&w, &ol4) && !meterfmt_rangewatch(&w, &ol4));
    CHECK(meterfmt_rangewatch(&w, &d3) && !meterfmt_rangewatch(&w, &d3));  // back down to range 3
    // Decimals alone (an OL frame has none to compare): numbers at one range index with another dot position
    struct meter_decoded a = dec(r2_2200), b = a;
    b.decimals = 2;
    meterfmt_rangewatch_reset(&w);
    CHECK(!meterfmt_rangewatch(&w, &a) && meterfmt_rangewatch(&w, &b) && !meterfmt_rangewatch(&w, &b));
    b.ol = true;
    b.decimals = 4;
    CHECK(!meterfmt_rangewatch(&w, &b) && !meterfmt_rangewatch(&w, &b));
}

// The trend: columns of the lowest and highest reading in a time slice, a ring of METER_TREND_N
// Auto hold: steady for a second holds the reading; a different steady one replaces it, within the band or near 0 does not
static struct meter_session ah;
static uint32_t ah_now;
static int ah_captures;

// Frames of V volts (2.948 V's frame shape: three decimals, so a count is 1 mV) every 33 ms for MS milliseconds
static void ah_run(double v, unsigned ms) {
    struct meter_decoded d = dec(F_DCV_2948);
    d.value = v;
    for (unsigned t = 0; t < ms; t += 33, ah_now += 33) ah_captures += meterfmt_session_feed_auto(&ah, &d, ah_now);
}

static void ah_ol(unsigned ms) {
    struct meter_decoded d = dec(F_DCV_2948);
    d.ol = true;
    d.value = 0;
    for (unsigned t = 0; t < ms; t += 33, ah_now += 33) ah_captures += meterfmt_session_feed_auto(&ah, &d, ah_now);
}

static void test_autohold(void) {
    meterfmt_session_reset(&ah, METER_FUNC_COUNT);
    meterfmt_session_autohold(&ah, true);
    ah_now = 5000;
    ah_captures = 0;
    ah_run(0.0002, 3000);  // open leads: nothing near zero is taken, however steady
    CHECK(ah_captures == 0 && !ah.held && ah.n == 0 && ah.have);  // the display follows the live reading meanwhile
    ah_run(4.700, 900);  // steady, but not for a second yet
    CHECK(ah_captures == 0 && !ah.held && near(ah.shown, 4.7));
    ah_run(4.700, 300);
    CHECK(ah_captures == 1 && ah.held && near(ah.shown, 4.7) && ah.n == 1);  // held, once: the caller beeps
    ah_run(4.700, 3000);
    CHECK(ah_captures == 1 && ah.n == 1);
    ah_run(4.703, 2000);  // noise: three counts
    ah_run(4.698, 2000);
    CHECK(ah_captures == 1 && near(ah.shown, 4.7));
    ah_run(4.9, 500);  // moves and settles: the display stays on the held value until the new one is steady
    CHECK(ah_captures == 1 && near(ah.shown, 4.7) && ah.held);
    ah_run(4.9, 700);
    CHECK(ah_captures == 2 && near(ah.shown, 4.9) && ah.n == 2 && near(ah.min, 4.7) && near(ah.max, 4.9));
    ah_ol(5000);  // leads lifted: OL, then zero: the held reading stays
    ah_run(0.0, 5000);
    ah_run(0.004, 5000);  // 4 counts: inside the zero threshold
    CHECK(ah_captures == 2 && near(ah.shown, 4.9) && ah.held);
    ah_run(4.905, 3000);  // five counts from the held value: inside the dead band
    CHECK(ah_captures == 2 && near(ah.shown, 4.9));
    ah_run(4.93, 1200);  // 30 counts, steady: replaces it
    CHECK(ah_captures == 3 && near(ah.shown, 4.93) && ah.n == 3 && near(meterfmt_session_avg(&ah), (4.7 + 4.9 + 4.93) / 3));
    // A ramp that never rests is never held; a reading that settles after it is
    meterfmt_session_autohold_release(&ah);
    CHECK(!ah.held);
    for (int i = 0; i < 200; i++) ah_run(1.0 + 0.02 * i, 33);  // 20 counts a frame
    CHECK(ah_captures == 3 && !ah.held);
    ah_run(4.99, 1100);
    CHECK(ah_captures == 4 && ah.held && near(ah.shown, 4.99));
    // Relative applies to the held reading; a manual hold overrides; a new function keeps the mode and drops the rest
    CHECK(meterfmt_session_rel(&ah, true) && near(ah.shown, 0));
    ah.hold = true;
    ah_run(2.0, 3000);
    CHECK(ah_captures == 4 && near(ah.raw_value, 4.99));
    meterfmt_session_autohold(&ah, true);  // turning it on again: the manual hold goes, nothing is held
    CHECK(!ah.hold && !ah.held && ah.autohold);
    struct meter_decoded dc = dec(F_ACV_0064);
    meterfmt_session_feed_auto(&ah, &dc, ah_now);
    CHECK(ah.func == METER_ACV && ah.autohold && !ah.held && ah.n == 0 && !ah.rel);
    meterfmt_session_autohold(&ah, false);
    CHECK(!ah.autohold && !ah.held);
    // Bands follow the range: 0.1 ohm a count at 986.7 ohm (decimals 4, kOHM), so 0.5 ohm is five counts, 3 ohm is thirty
    meterfmt_session_reset(&ah, METER_FUNC_COUNT);
    meterfmt_session_autohold(&ah, true);
    ah_captures = 0;
    struct meter_decoded k = dec(F_KOHM);
    for (int i = 0; i < 40; i++, ah_now += 33) ah_captures += meterfmt_session_feed_auto(&ah, &k, ah_now);
    CHECK(ah_captures == 1 && near(ah.shown, 986.7));
    k.value += 0.5;
    for (int i = 0; i < 80; i++, ah_now += 33) ah_captures += meterfmt_session_feed_auto(&ah, &k, ah_now);
    CHECK(ah_captures == 1);
    k.value += 3.0;
    for (int i = 0; i < 80; i++, ah_now += 33) ah_captures += meterfmt_session_feed_auto(&ah, &k, ah_now);
    CHECK(ah_captures == 2 && near(ah.shown, 990.2));
    // The plain feed is untouched by auto hold's fields
    struct meter_session plain;
    meterfmt_session_reset(&plain, METER_FUNC_COUNT);
    feed(&plain, F_DCV_2948);
    CHECK(!plain.autohold && !plain.held && plain.n == 1);
}

static void test_trend(void) {
    static struct meter_trend t;
    meterfmt_trend_reset(&t);
    uint32_t seq = t.seq;
    for (int i = 0; i < 5; i++) meterfmt_trend_push(&t, (float)i, (float)i + 0.5f);
    CHECK(t.n == 5 && t.first == 0 && t.lo[4] == 4.0f && t.hi[4] == 4.5f && t.seq == seq + 5);
    for (int i = 5; i < METER_TREND_N + 7; i++) meterfmt_trend_push(&t, (float)i, (float)i);
    CHECK(t.n == METER_TREND_N && t.first == 7);
    CHECK(t.lo[t.first] == 7.0f && t.lo[(t.first + METER_TREND_N - 1) % METER_TREND_N] == METER_TREND_N + 6);
    meterfmt_trend_reset(&t);
    CHECK(t.n == 0 && t.first == 0);

    // The spans: 240 columns each; the column's time is the span's 240th, 10 s to 1 h
    CHECK(meterfmt_span_column_ms(METER_SPAN_10S) * METER_TREND_N >= 10000 && meterfmt_span_column_ms(METER_SPAN_10S) * METER_TREND_N < 10200);
    CHECK(meterfmt_span_column_ms(METER_SPAN_1MIN) * METER_TREND_N == 60000);
    CHECK(meterfmt_span_column_ms(METER_SPAN_10MIN) * METER_TREND_N == 600000);
    CHECK(meterfmt_span_column_ms(METER_SPAN_1H) * METER_TREND_N == 3600000);
    CHECK_STR(meterfmt_span_name(METER_SPAN_10S), "10s");
    CHECK_STR(meterfmt_span_name(METER_SPAN_1H), "1h");
    CHECK_STR(meterfmt_span_name(9), "1min");  // out of range: the default
    uint8_t good = METER_SPANS - 1, bad = METER_SPANS;
    CHECK(meterfmt_span_valid(&good) && !meterfmt_span_valid(&bad));

    // 100 ms columns, a sample every 50 ms: two to a column; the third (at 100 ms) closes it
    meterfmt_trend_reset(&t);
    meterfmt_trend_step(&t, 0, 100, 5.0f);
    meterfmt_trend_step(&t, 50, 100, 9.0f);
    CHECK(t.n == 0);
    meterfmt_trend_step(&t, 100, 100, 7.0f);
    CHECK(t.n == 1 && t.lo[0] == 5.0f && t.hi[0] == 9.0f);
    // OL only: an OL column; gaps only: a gap; a number among them wins; no sample: no column
    meterfmt_trend_reset(&t);
    meterfmt_trend_step(&t, 0, 100, __builtin_inff());
    meterfmt_trend_step(&t, 50, 100, __builtin_inff());
    meterfmt_trend_step(&t, 100, 100, __builtin_nanf(""));
    meterfmt_trend_step(&t, 150, 100, __builtin_nanf(""));
    meterfmt_trend_step(&t, 200, 100, -2.0f);
    meterfmt_trend_step(&t, 250, 100, __builtin_inff());
    meterfmt_trend_step(&t, 300, 100, 0.0f);
    CHECK(t.n == 3);
    CHECK(__builtin_isinf(t.lo[0]) && __builtin_isinf(t.hi[0]));
    CHECK(t.lo[1] != t.lo[1] && t.hi[1] != t.hi[1]);
    CHECK(t.lo[2] == -2.0f && t.hi[2] == -2.0f);
    // Stopped feeding (hold) for a minute: it resumes with one column, not 600 empty ones
    meterfmt_trend_reset(&t);
    meterfmt_trend_step(&t, 0, 100, 1.0f);
    meterfmt_trend_step(&t, 50, 100, 2.0f);
    meterfmt_trend_step(&t, 60100, 100, 3.0f);
    CHECK(t.n == 1 && t.lo[0] == 1.0f && t.hi[0] == 2.0f && t.at == 60100);
    meterfmt_trend_step(&t, 60150, 100, 4.0f);
    meterfmt_trend_step(&t, 60200, 100, 5.0f);
    CHECK(t.n == 2 && t.lo[1] == 3.0f && t.hi[1] == 4.0f);
    // 10 s span: 42 ms columns, a sample every 20 ms; 1 h: 15 s columns hold 750 samples each
    meterfmt_trend_reset(&t);
    uint32_t now = 0;
    for (int i = 0; i < 500; i++, now += 20) meterfmt_trend_step(&t, now, meterfmt_span_column_ms(METER_SPAN_10S), (float)i);
    CHECK(t.n >= 230 && t.n <= 240 && t.hi[0] - t.lo[0] <= 40.0f);
    meterfmt_trend_reset(&t);
    now = 0;
    for (int i = 0; i < 3000; i++, now += 20) meterfmt_trend_step(&t, now, meterfmt_span_column_ms(METER_SPAN_1H), (float)(i % 100));
    CHECK(t.n == 3 && t.lo[1] == 0.0f && t.hi[1] == 99.0f);  // 60 s of samples: three 15 s columns closed, a fourth open
}

// F1-F4: only F3, and F4 from current, reach a current function; every key stays in its group and cycles it
static void test_f_key(void) {
    for (int f = 0; f < METER_FUNC_COUNT; f++) {
        enum meter_func t = (enum meter_func)f;
        for (int k = 0; k < 4; k++) {
            for (int fq = 0; fq < 2; fq++) {
                enum meter_func n = meterfmt_f_key(k, t, fq);
                CHECK(!meterfmt_is_current(n) || k == 2 || (k == 3 && meterfmt_is_current(t)));
                CHECK(n != METER_FREQ || (fq && k == 0));
            }
        }
    }
    CHECK(meterfmt_f_key(0, METER_DCV, true) == METER_ACV && meterfmt_f_key(0, METER_ACV, true) == METER_FREQ);
    CHECK(meterfmt_f_key(0, METER_ACV, false) == METER_DCV && meterfmt_f_key(0, METER_FREQ, true) == METER_DCV);
    CHECK(meterfmt_f_key(1, METER_DIODE, false) == METER_CAP && meterfmt_f_key(1, METER_CAP, false) == METER_OHM);
    CHECK(meterfmt_f_key(2, METER_DCV, false) == METER_DCA && meterfmt_f_key(2, METER_DCA, false) == METER_ACA);
    CHECK(meterfmt_f_key(3, METER_DCV, false) == METER_DCMV && meterfmt_f_key(3, METER_DCMV, false) == METER_ACMV);
    CHECK(meterfmt_f_key(3, METER_ACA, false) == METER_DCMA && meterfmt_f_key(3, METER_DCMA, false) == METER_ACMA);
}

int main(void) {
    test_f_key();
    test_decode();
    test_tables();
    test_freq();
    test_temp_func();
    test_numbers();
    test_dbm();
    test_jack();
    test_hazard();
    test_diode_beep();
    test_session();
    test_rangewatch();
    test_autohold();
    test_trend();
    test_scpi();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
