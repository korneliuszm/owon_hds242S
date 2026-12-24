// selfcal.c on a model of the scope: per range and channel a stock offset at 0 V that the position DAC trim moves,
// and for CH1 a 250 MS/s record whose two ADC halves differ in gain by an amount the 5A trim moves (which half comes
// first, the tone's phase, noise, the half offset and the DAC's image at fs/2 - f all vary per record). What the two
// steps find, what they refuse (a signal, a clipped input, no cable), the restore after a refusal or a cancel, and
// the analysis (image power, dB) on their own.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "selfcal.h"

static int failures, checks;

#define CHECK(cond, ...)                           \
    do {                                           \
        checks++;                                  \
        if (!(cond)) {                             \
            failures++;                            \
            printf("%s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                   \
            printf("\n");                          \
        }                                          \
    } while (0)

static const unsigned MV[10] = {10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000};
static const char *const NAME[10] = {"10mV", "20mV", "50mV", "100mV", "200mV", "500mV", "1V", "2V", "5V", "10V"};
static const double NOMINAL_DPC[10] = {1.86, 3.71, 9.28, 18.45, 36.67, 1.87, 3.71, 7.44, 18.55, 37.61};

static struct model {
    double off[2][10], dpc[2][10];  // the unit's offset at 0 V in counts, true DAC units a count
    double gdiff0[10], gstep[10];   // half B's gain error at 5A trim 0, and what a step of it moves
    double noise, half_off, dac_img;
    double sig_pp[2], dc_ext[2];  // zero step: a signal or a level on an input
    bool connected;               // image step: Gen Out on CH1
    double load;                  // the share of the generator's amplitude that arrives
    int range[2];
    struct ilv_cal trims;
    int begins, ends, set_trims, reads, step_seen;
    int gen_mv;
    bool allow_begin, ready;
    unsigned long long rng;
    double hum_mv_pp, hum_hz, slow_pp, sig_hz_pp;  // zero step: mains hum (mV pp), a 3 Hz signal, a 1 kHz one (counts pp)
    uint32_t t, changed_at, last_read;  // the model's clock: a record taken too soon after a change or a read is stale
    int stale_reads;
} M;

static bool poll_t(uint32_t t);
static double uni(void) {
    M.rng ^= M.rng << 13;
    M.rng ^= M.rng >> 7;
    M.rng ^= M.rng << 17;
    return (double)(M.rng >> 11) / 9007199254740992.0;
}
static double gauss(void) { return sqrt(-2 * log(uni() + 1e-300)) * cos(6.283185307179586 * uni()); }
static int sat(double v) { return v > 127 ? 127 : v < -127 ? -127 : (int)floor(v + 0.5); }

static bool poll_t(uint32_t t) {
    M.t = t;
    return selfcal_poll(t);
}

static bool op_begin(void *c, enum selfcal_step s, char *why, size_t cap) {
    (void)c;
    (void)cap;
    if (!M.allow_begin) {
        strcpy(why, "refused by the model");
        return false;
    }
    M.begins++;
    M.step_seen = s;
    M.changed_at = M.t;
    return true;
}
static void op_end(void *c) {
    (void)c;
    M.ends++;
}
static unsigned op_mv(void *c, int r) {
    (void)c;
    return MV[r];
}
static const char *op_name(void *c, int r) {
    (void)c;
    return NAME[r];
}
static bool op_set_range(void *c, int r) {
    (void)c;
    M.range[0] = M.range[1] = r;
    M.changed_at = M.t;
    return true;
}
static bool op_ready(void *c) {
    (void)c;
    return M.ready;
}
static const struct ilv_cal *op_trims(void *c) {
    (void)c;
    return &M.trims;
}
static bool op_set_trims(void *c, const struct ilv_cal *t) {
    (void)c;
    if (!ilv_valid(t)) return false;
    M.trims = *t;
    M.set_trims++;
    M.changed_at = M.t;
    return true;
}
static float op_dpc(void *c, int ch, int r) {
    (void)c;
    (void)ch;
    return (float)NOMINAL_DPC[r];
}
static bool op_gen(void *c, int mv) {
    (void)c;
    M.gen_mv = mv;
    return true;
}

static int8_t rec[SELFCAL_N];

static const int8_t *op_read(void *c, int ch) {
    (void)c;
    M.reads++;
    int r = M.range[ch - 1];
    uint32_t since = M.t - (M.changed_at > M.last_read ? M.changed_at : M.last_read), fresh = M.step_seen == SELFCAL_ZERO ? 300 : 80;
    M.last_read = M.t;
    if (since < fresh) {  // the acquisition has not refilled: what the front end did a moment ago, a mess
        M.stale_reads++;
        for (unsigned n = 0; n < SELFCAL_N; n++) rec[n] = (int8_t)sat(40 * gauss());
        return rec;
    }
    if (M.step_seen == SELFCAL_ZERO) {
        double base = M.off[ch - 1][r] - M.trims.r[r].zero[ch - 1] / M.dpc[ch - 1][r] + M.dc_ext[ch - 1];
        double ph = 6.283185307179586 * uni();
        for (unsigned n = 0; n < SELFCAL_N; n++) {
            double cnt = 25.0 / MV[r];  // counts a millivolt
            double sig = M.sig_pp[ch - 1] / 2 * sin(6.283185307179586 * 17 * n / SELFCAL_N + ph);
            sig += M.hum_mv_pp * cnt / 2 * sin(6.283185307179586 * M.hum_hz * n / SELFCAL_ZERO_RATE_HZ + ph * 3);
            sig += M.slow_pp / 2 * sin(6.283185307179586 * 3 * n / SELFCAL_ZERO_RATE_HZ + ph * 7);
            sig += M.sig_hz_pp / 2 * sin(6.283185307179586 * 1000 * n / SELFCAL_ZERO_RATE_HZ + ph * 5);
            rec[n] = (int8_t)sat(base + sig + M.noise * gauss());
        }
        return rec;
    }
    double amp = 0;
    if (M.connected) amp = (double)M.gen_mv / 2 / ((double)MV[r] / 25) * M.load;
    double gb = M.gdiff0[r] - M.gstep[r] * M.trims.r[r].d5a;  // half B's gain over half A's
    int par = uni() < 0.5;                                     // which half is the record's first sample
    double ph = 6.283185307179586 * uni(), phd = 1.1;
    for (unsigned n = 0; n < SELFCAL_N; n++) {
        double t = 6.283185307179586 * n / SELFCAL_N;
        double v = amp * sin(t + ph);
        bool b = ((n + (unsigned)par) & 1U) != 0;
        double x = v * (b ? 1 + gb : 1.0) + (b ? M.half_off : 0.0);
        x += M.dac_img * amp * ((n & 1U) ? -1 : 1) * sin(t + ph + phd);  // the DAC's image at the same line
        rec[n] = (int8_t)sat(x + M.noise * gauss());
    }
    return rec;
}

static uint32_t op_settle(void *c, uint32_t ms) { return (void)c, ms; }
static const struct selfcal_ops OPS = {NULL, op_begin, op_end, op_mv, op_name, op_set_range, op_ready, op_read, op_trims,
                                       op_set_trims, op_dpc, op_gen, op_settle};

// this unit's measured offsets at 0 V (mV at the BNC) as counts, and gain trims 13/13/13/12/14/10/8/30/30/30
static void model_reset(unsigned long long seed) {
    memset(&M, 0, sizeof M);
    M.rng = seed;
    static const double mv1[10] = {-2.8, -3.2, -1.9, -3.4, -4.5, -11, 0.6, 3.4, 10, 20};
    static const double mv2[10] = {-2.8, -3.2, -2.6, -5.0, -6.9, -28, 4.6, 21.7, 65, 100};
    static const double vert[10] = {13, 13, 13, 12, 14, 10, 8, 30, 30, 30};
    for (int r = 0; r < 10; r++) {
        M.off[0][r] = mv1[r] / ((double)MV[r] / 25);
        M.off[1][r] = mv2[r] / ((double)MV[r] / 25);
        M.dpc[0][r] = NOMINAL_DPC[r] * 1.07;  // the DAC is not quite what the record says
        M.dpc[1][r] = NOMINAL_DPC[r] * 0.95;
        M.gstep[r] = r >= 7 ? 0.0007 : 0.0014;
        M.gdiff0[r] = M.gstep[r] * vert[r];
    }
    M.noise = 0.8;
    M.half_off = 0.3;
    M.dac_img = 2.5e-4;
    M.connected = true;
    M.load = 1.0;
    M.allow_begin = M.ready = true;
    selfcal_init(&OPS);
}

static bool run(enum selfcal_step s, uint32_t *elapsed_ms, int *progress_ok) {
    uint32_t t = 1000;
    M.t = t;
    if (!selfcal_start(s, t)) return false;
    int last = 0;
    *progress_ok = 1;
    for (; t < 1000 + 300000U; t += 20) {
        bool end = poll_t(t);
        int p = selfcal_progress();
        if (p < last || p > 1000) *progress_ok = 0;
        last = p;
        if (end) {
            *elapsed_ms = t - 1000;
            return true;
        }
    }
    *elapsed_ms = 300000;
    return true;  // never ended: the checks on the state fail
}

static void test_analyse(void) {
    static int8_t x[SELFCAL_N];
    // a pure tone: no image beyond the 8-bit rounding
    double A = 75;
    for (unsigned n = 0; n < SELFCAL_N; n++) x[n] = (int8_t)floor(A * sin(6.283185307179586 * n / SELFCAL_N + 0.4) + 0.5);
    struct selfcal_rec r;
    selfcal_analyse(x, &r);
    CHECK(fabs(r.amp - A) < 0.3, "tone amplitude %f", r.amp);
    CHECK(r.power < 1e-6 && !r.clip && r.pp >= 148 && r.pp <= 150, "pure tone: power %g pp %d", r.power, r.pp);
    // half B with a gain error g: the image is g/2 of the tone, whichever half starts
    for (int par = 0; par < 2; par++) {
        double g = 0.014;
        for (unsigned n = 0; n < SELFCAL_N; n++) {
            double v = 120 * sin(6.283185307179586 * n / SELFCAL_N + 1.3);
            x[n] = (int8_t)floor(v * (((n + (unsigned)par) & 1U) ? 1 + g : 1.0) + 0.5);
        }
        selfcal_analyse(x, &r);
        double want = (g / 2) * (g / 2) * (1 - 0.0);
        CHECK(fabs(r.power / want - 1) < 0.06, "parity %d image power %g, want %g", par, r.power, want);
    }
    // a DC level and the fs/2 offset line fall in no bin
    for (unsigned n = 0; n < SELFCAL_N; n++) x[n] = (int8_t)(10 + ((n & 1U) ? 3 : -3));
    selfcal_analyse(x, &r);
    CHECK(r.power < 1e-9 || r.amp < 0.01, "dc and half-rate line: amp %f", r.amp);
    CHECK(fabs(r.mean - 10) < 1e-6, "mean %f", r.mean);
    // the dB conversion against libm
    static const double ps[] = {1.0, 0.5, 2.5e-5, 1e-7, 4.9e-9, 0.37, 1e-3, 3.0};
    for (unsigned i = 0; i < sizeof ps / sizeof ps[0]; i++) {
        double want = 100 * log10(ps[i]);
        CHECK(fabs(selfcal_tenth_db(ps[i]) - want) <= 0.55, "dB of %g: %d, want %.2f", ps[i], selfcal_tenth_db(ps[i]), want);
    }
    CHECK(selfcal_tenth_db(0) <= -300 && selfcal_tenth_db(-1) <= -300, "no power is the floor");
    // a clipped record
    for (unsigned n = 0; n < SELFCAL_N; n++) x[n] = (int8_t)(n % 50 == 0 ? 127 : 0);
    selfcal_analyse(x, &r);
    CHECK(r.clip, "127 is a clip");
}

static void test_zero(void) {
    model_reset(88172645463325252ULL);
    uint32_t ms;
    int pok;
    CHECK(run(SELFCAL_ZERO, &ms, &pok), "starts");
    CHECK(selfcal_state() == SELFCAL_DONE, "zero step done: %d (%s)", selfcal_state(), selfcal_message());
    CHECK(M.begins == 1 && M.ends == 1, "set up and restored once (%d, %d)", M.begins, M.ends);
    CHECK(pok && selfcal_progress() == 1000, "progress rises to 1000");
    CHECK(ms > 10000 && ms < 40000, "takes %u ms", ms);
    const struct selfcal_report *rp = selfcal_report();
    CHECK(rp->zero_done && !rp->image_done, "report flags");
    double worst = 0;
    for (int r = 0; r < 10; r++) {
        for (int k = 0; k < 2; k++) {
            double left = M.off[k][r] - M.trims.r[r].zero[k] / M.dpc[k][r];
            if (fabs(left) > worst) worst = fabs(left);
            CHECK(fabs(left) <= 0.4, "CH%d %s: %.2f counts left (trim %d)", k + 1, NAME[r], left, M.trims.r[r].zero[k]);
            CHECK(rp->r[r].zero[k] == M.trims.r[r].zero[k], "report holds the trim");
            // the offset the trim removes, from the nominal DAC size (the model's differs by 5-7 %), within 0.6 count and 12 %
            double want_uv = M.off[k][r] * MV[r] * 40, got_uv = (double)selfcal_offset_uv(rp->r[r].zero[k], (float)NOMINAL_DPC[r], MV[r]);
            CHECK(fabs(got_uv - want_uv) <= 0.6 * MV[r] * 40 + 0.12 * fabs(want_uv), "CH%d %s offset %.0f uV, true %.0f", k + 1,
                  NAME[r], got_uv, want_uv);
            CHECK(abs(rp->r[r].left_cc[k]) <= 40, "reported left %d", rp->r[r].left_cc[k]);
        }
    }
    CHECK(rp->r[5].zero[1] > 0 || rp->r[5].zero[1] < 0, "CH2 500 mV needed a trim");
    printf("zero: worst left %.2f counts in %u s; CH1 10 mV trim %d, CH2 500 mV trim %d\n", worst, ms / 1000, M.trims.r[0].zero[0],
           M.trims.r[5].zero[1]);
    CHECK(selfcal_offset_uv(-14, 1.86f, 10) < -2800 && selfcal_offset_uv(-14, 1.86f, 10) > -3100, "10 mV offset %ld uV",
          selfcal_offset_uv(-14, 1.86f, 10));

    // run again from the stored trims: nothing left to correct, the same trims
    CHECK(run(SELFCAL_ZERO, &ms, &pok) && selfcal_state() == SELFCAL_DONE, "second run");
    for (int r = 0; r < 10; r++) {
        for (int k = 0; k < 2; k++) {
            CHECK(fabs(M.off[k][r] - M.trims.r[r].zero[k] / M.dpc[k][r]) <= 0.4, "second run: CH%d %s", k + 1, NAME[r]);
        }
    }
    CHECK(M.stale_reads == 0, "never reads a record the acquisition has not refilled (%d)", M.stale_reads);
}

static void zero_ok(const char *what) {
    uint32_t ms;
    int pok;
    run(SELFCAL_ZERO, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_DONE, "%s: %s", what, selfcal_message());
    for (int r = 0; r < 10; r++) {
        for (int k = 0; k < 2; k++) {
            double left = M.off[k][r] - M.trims.r[r].zero[k] / M.dpc[k][r];
            CHECK(fabs(left) <= 0.45, "%s: CH%d %s left %.2f counts", what, k + 1, NAME[r], left);
        }
    }
    CHECK(M.stale_reads == 0, "%s: %d stale records read", what, M.stale_reads);
}

static void test_hum(void) {
    for (int hz = 50; hz <= 60; hz += 10) {  // the open input's mains hum: 12 counts pp at 10 mV, 25 with more of it
        model_reset(31ULL + (unsigned long long)hz);
        M.hum_hz = hz;
        M.hum_mv_pp = 4.8;
        char t[40];
        snprintf(t, sizeof t, "%d Hz hum, 12 counts", hz);
        zero_ok(t);
        model_reset(41ULL + (unsigned long long)hz);
        M.hum_hz = hz * 1.004;  // the mains drifts
        M.hum_mv_pp = 8;
        snprintf(t, sizeof t, "%d Hz hum, 20 counts", hz);
        zero_ok(t);
    }
    uint32_t ms;
    int pok;
    model_reset(7777ULL);  // too much hum: 35 counts at 10 mV
    M.hum_hz = 50;
    M.hum_mv_pp = 14;
    run(SELFCAL_ZERO, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_FAILED && strstr(selfcal_message(), "10mV") && strstr(selfcal_message(), "signal"), "too much: %s",
          selfcal_message());
    model_reset(7778ULL);  // a slow signal of 20 counts: the mean of each record moves
    M.slow_pp = 20;
    run(SELFCAL_ZERO, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_FAILED && strstr(selfcal_message(), "unsteady"), "slow signal: %s", selfcal_message());
    model_reset(7779ULL);  // a 1 kHz signal of 20 counts at 100 mV/div, where only 10 counts of noise pass
    M.sig_hz_pp = 20;
    run(SELFCAL_ZERO, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_FAILED, "signal: %s", selfcal_message());
    // up to 30 counts at 10-50 mV/div pass as hum when the mean is steady: a 1 kHz signal that small is not told apart there
    CHECK(strstr(selfcal_message(), "CH1 100mV") != NULL, "refused where only 10 counts pass: %s", selfcal_message());
    model_reset(7780ULL);  // an earlier, wrong trim must not make the run refuse: it starts from stock's registers
    M.trims.r[0].zero[0] = 300;
    M.trims.r[5].zero[1] = -400;
    zero_ok("a wrong old trim");
    model_reset(7781ULL);  // a wrong old trim and a refusal: the old trim comes back
    M.trims.r[0].zero[0] = 300;
    M.sig_pp[1] = 30;
    struct ilv_cal old = M.trims;
    run(SELFCAL_ZERO, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_FAILED && memcmp(&old, &M.trims, sizeof old) == 0, "refused: the stored trims are as they were");
}

static void test_zero_refusals(void) {
    uint32_t ms;
    int pok;
    // a signal on CH2 at 1 V/div (range 6): refused, nothing stored, everything restored
    model_reset(1234567ULL);
    M.trims.r[3].zero[0] = 17;  // a trim from before: it must come back
    struct ilv_cal old = M.trims;
    M.sig_pp[1] = 30;
    run(SELFCAL_ZERO, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_FAILED, "signal: %d", selfcal_state());
    CHECK(strstr(selfcal_message(), "CH2") && strstr(selfcal_message(), "signal"), "message: %s", selfcal_message());
    CHECK(memcmp(&old, &M.trims, sizeof old) == 0, "trims as before");
    CHECK(M.ends == 1, "settings restored (%d)", M.ends);
    CHECK(selfcal_report()->zero_done == false && selfcal_report()->r[0].zero[0] == 0, "report keeps nothing from it");

    // a refusal is not remembered: the cause removed, the next run in the same session goes through
    M.sig_pp[1] = 0;
    run(SELFCAL_ZERO, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_DONE && selfcal_report()->zero_done && !strstr(selfcal_message(), "CH2: signal"),
          "after a refusal: %s", selfcal_message());
    for (int r = 0; r < 10; r++) CHECK(fabs(M.off[1][r] - M.trims.r[r].zero[1] / M.dpc[1][r]) <= 0.4, "range %d left", r);
    CHECK(M.trims.r[3].zero[0] != 17, "the run's own trims replace the old one");

    model_reset(99ULL);  // a level of 20 counts
    M.dc_ext[0] = 25;
    run(SELFCAL_ZERO, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_FAILED && strstr(selfcal_message(), "0 V"), "level: %s", selfcal_message());
    CHECK(ilv_is_zero(&M.trims) && M.ends == 1, "nothing stored");

    model_reset(7ULL);  // a big signal that clips
    M.sig_pp[0] = 400;
    run(SELFCAL_ZERO, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_FAILED && strstr(selfcal_message(), "clips"), "clip: %s", selfcal_message());
    CHECK(ilv_is_zero(&M.trims), "nothing stored");

    model_reset(5ULL);  // a DAC that moves the wrong way
    for (int r = 0; r < 10; r++) M.dpc[0][r] = -M.dpc[0][r];
    run(SELFCAL_ZERO, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_FAILED, "wrong way: %s", selfcal_message());
    CHECK(ilv_is_zero(&M.trims) && M.ends == 1, "restored");

    model_reset(5ULL);  // refused to start
    M.allow_begin = false;
    CHECK(!selfcal_start(SELFCAL_ZERO, 0) && selfcal_state() == SELFCAL_FAILED && !selfcal_active(), "refused");
    CHECK(strstr(selfcal_message(), "model") && M.ends == 0, "reason kept, nothing to restore");
}

static void test_image(unsigned long long seed, double load) {
    model_reset(seed);
    M.load = load;
    uint32_t ms;
    int pok;
    run(SELFCAL_IMAGE, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_DONE, "image step done: %d (%s)", selfcal_state(), selfcal_message());
    CHECK(M.begins == 1 && M.ends == 1 && pok, "set up and restored once, progress ok");
    const struct selfcal_report *rp = selfcal_report();
    static const int vert[10] = {13, 13, 13, 12, 14, 10, 8, 30, 30, 30};
    printf("image (load %.1f, %u s): d5a", load, ms / 1000);
    for (int r = 0; r < 10; r++) {
        int want = vert[r] > 24 ? 24 : vert[r];
        printf(" %d%s", rp->r[r].d5a, rp->r[r].flags & SCR_COPIED ? "c" : "");
        if (rp->r[r].flags & SCR_IMAGE) {
            CHECK(abs(rp->r[r].d5a - want) <= 1, "%s: d5a %d, true %d", NAME[r], rp->r[r].d5a, want);
            CHECK(M.trims.r[r].d5a == rp->r[r].d5a, "stored");
            if (want < 24) CHECK(rp->r[r].db_after < rp->r[r].db_before - 100, "%s: image %d -> %d (tenths of dB)", NAME[r],
                                 rp->r[r].db_before, rp->r[r].db_after);
        } else {
            CHECK(rp->r[r].flags & SCR_COPIED, "%s is copied", NAME[r]);
        }
    }
    printf("\n");
    CHECK(rp->r[7].flags & SCR_LIMIT && rp->r[7].d5a == 24, "2 V is at the limit (gain difference of 30 steps)");
    CHECK(rp->r[0].db_before < -400 && rp->r[0].db_before > -520, "10 mV image before %d", rp->r[0].db_before);
    // 5 V and 10 V have too weak a tone from 5 Vpp: the nearest measured range's trim
    CHECK((rp->r[8].flags & SCR_COPIED) && rp->r[8].d5a == rp->r[7].d5a && rp->r[9].d5a == rp->r[7].d5a, "5 V, 10 V take 2 V's");
    CHECK(M.gen_mv > 0 && M.gen_mv <= 5000, "generator amplitude %d", M.gen_mv);
    CHECK(rp->image_done && !rp->zero_done, "report flags");
}

static void test_image_refusals(void) {
    uint32_t ms;
    int pok;
    model_reset(3ULL);
    M.connected = false;
    run(SELFCAL_IMAGE, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_FAILED && strstr(selfcal_message(), "no signal"), "no cable: %s", selfcal_message());
    CHECK(strstr(selfcal_message(), "10mV"), "named at its range: %s", selfcal_message());
    CHECK(ilv_is_zero(&M.trims) && M.ends == 1, "nothing stored, restored");
    CHECK(ms < 4000, "refused at the first range: %u ms", ms);

    model_reset(4ULL);
    M.load = 2.0;  // twice what the generator is asked for: clips
    run(SELFCAL_IMAGE, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_FAILED && strstr(selfcal_message(), "clips"), "clip: %s", selfcal_message());
    CHECK(ilv_is_zero(&M.trims) && M.ends == 1, "nothing stored, restored");

    model_reset(6ULL);  // a signal everywhere too weak to measure
    M.load = 0.2;
    run(SELFCAL_IMAGE, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_FAILED, "weak: %d %s", selfcal_state(), selfcal_message());
    model_reset(6ULL);  // 5 V and 10 V at 0.4 of the amplitude: still at least one range measured
    M.load = 0.5;       // through a 50 ohm feed-through
    run(SELFCAL_IMAGE, &ms, &pok);
    CHECK(selfcal_state() == SELFCAL_DONE, "feed-through: %s", selfcal_message());
    CHECK(!(selfcal_report()->r[7].flags & SCR_IMAGE), "2 V is too weak at half amplitude (15 counts)");
    CHECK(selfcal_report()->r[7].d5a == selfcal_report()->r[6].d5a, "so it takes 1 V's (%d)", selfcal_report()->r[7].d5a);
}

static void test_cancel(void) {
    for (int step = 0; step < 2; step++) {
        for (uint32_t at = 20; at < 40000; at += 3700) {
            model_reset(42ULL + at);
            M.trims.r[2].d5a = 5;
            M.trims.r[4].zero[1] = -9;
            struct ilv_cal old = M.trims;
            uint32_t t = 100;
            selfcal_start((enum selfcal_step)step, t);
            bool ended = false;
            for (; t < 100 + at; t += 20) ended = poll_t(t) || ended;
            if (ended) continue;
            CHECK(selfcal_active(), "step %d active at %u ms", step, at);
            selfcal_cancel();
            CHECK(!selfcal_active() && selfcal_state() == SELFCAL_CANCELLED, "cancelled");
            CHECK(memcmp(&old, &M.trims, sizeof old) == 0, "step %d at %u ms: trims back", step, at);
            CHECK(M.ends == 1, "step %d at %u ms: settings back", step, at);
            CHECK(!poll_t(t + 20) && M.ends == 1, "nothing more after a cancel");
            selfcal_cancel();
            CHECK(M.ends == 1, "a second cancel does nothing");
        }
    }
    model_reset(11ULL);  // busy: a second start is refused
    CHECK(selfcal_start(SELFCAL_ZERO, 0) && !selfcal_start(SELFCAL_IMAGE, 0), "one at a time");
    selfcal_cancel();
    model_reset(12ULL);  // the record buffer in use: it waits
    M.ready = false;
    selfcal_start(SELFCAL_ZERO, 0);
    for (uint32_t t = 0; t < 20000; t += 20) poll_t(t);
    CHECK(selfcal_active() && M.reads == 0, "waits for the record buffer (%d reads)", M.reads);
    M.ready = true;
    for (uint32_t t = 20000; t < 20400; t += 20) poll_t(t);
    CHECK(M.reads > 0, "and goes on");
    selfcal_cancel();
}

static void test_reset(void) {
    model_reset(21ULL);
    uint32_t ms;
    int pok;
    run(SELFCAL_ZERO, &ms, &pok);
    M.trims.r[3].db3 = 2;
    M.trims.d0 = 1;
    M.trims.r[4].d5a = 9;
    selfcal_reset_trims();
    bool z = true;
    for (int r = 0; r < 10; r++) z = z && !M.trims.r[r].d5a && !M.trims.r[r].zero[0] && !M.trims.r[r].zero[1];
    CHECK(z, "zero and 5A trims cleared");
    CHECK(M.trims.r[3].db3 == 2 && M.trims.d0 == 1, "B3 and D0 left alone");
    CHECK(!selfcal_report()->zero_done && selfcal_report()->r[0].db_after == SELFCAL_NO_LEVEL, "report cleared");
}

int main(void) {
    test_analyse();
    test_zero();
    test_zero_refusals();
    test_hum();
    test_image(88172645463325252ULL, 1.0);
    test_image(1ULL << 40 | 77, 1.0);
    test_image(31337ULL, 0.8);
    test_image_refusals();
    test_cancel();
    test_reset();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
