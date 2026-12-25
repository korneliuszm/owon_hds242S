#include "selfcal.h"

#include <string.h>

#include "gen.h"  // the amplitude limits only
#include "hot.h"

// ---- limits (docs/internals.md "Self calibration") ----

#define ZERO_TOL 0.3f         // counts: a reading this close to 0 needs no more correction
#define ZERO_FAIL 1.0f        // counts left after the last correction that still refuse
#define ZERO_QUIET_PP 10      // peak-peak counts of a quiet input
#define ZERO_HUM_PP 30        // at 10-50 mV/div an open input picks up hum: up to this if three records agree on the mean
#define ZERO_HUM_RANGES 3     // ranges 0-2
#define ZERO_HUM_SPREAD 0.3f  // counts: the means of those three records may differ this much
#define ZERO_MAX_OFF 20.0f    // counts: a mean further from 0 is not an open input
#define ZERO_MAX_ITER 4       // corrections per range
#define RANGE_MS 1000U        // after a range change (the relay's 100 ms and 400 ms hold included)
#define TRIM_MS 500U          // after a position DAC change: a full 10 ms/div record is 160 ms
#define D5A_MS 100U           // after a 5A change, and between two records, at 2 us/div
#define FRESH_MS 400U         // between two zero records at 10 ms/div
#define IMG_MIN_AMP 20.0f     // counts: a weaker tone has no reliable image
#define IMG_EXPECT_MIN 30.0f  // the tone we asked for (counts): below it a missing signal is not an error
#define IMG_NO_SIGNAL 0.15f   // measured / asked for: less is "nothing connected"
#define IMG_REC_STRONG 2U     // records averaged per point (4 below IMG_STRONG_AMP)
#define IMG_REC_WEAK 4U
#define IMG_STRONG_AMP 40.0f
#define IMG_MAX_EVAL 6
#define IMG_STEP 12           // the first three points: -12, 0, +12
#define IMG_DIV 6.0f          // the tone's size asked for: this many divisions peak-peak

// ---- the analysis of one record ----

// e^(j 2 pi k / 32): the oscillator is re-seeded every 250 samples from here, so float rotation never drifts
static const float seed[32][2] = {
    {1.0f, 0.0f},          {0.98078528f, 0.195090322f},  {0.923879533f, 0.382683432f},  {0.831469612f, 0.555570233f},
    {0.707106781f, 0.707106781f}, {0.555570233f, 0.831469612f}, {0.382683432f, 0.923879533f}, {0.195090322f, 0.98078528f},
    {0.0f, 1.0f},          {-0.195090322f, 0.98078528f}, {-0.382683432f, 0.923879533f}, {-0.555570233f, 0.831469612f},
    {-0.707106781f, 0.707106781f}, {-0.831469612f, 0.555570233f}, {-0.923879533f, 0.382683432f}, {-0.98078528f, 0.195090322f},
    {-1.0f, 0.0f},         {-0.98078528f, -0.195090322f}, {-0.923879533f, -0.382683432f}, {-0.831469612f, -0.555570233f},
    {-0.707106781f, -0.707106781f}, {-0.555570233f, -0.831469612f}, {-0.382683432f, -0.923879533f}, {-0.195090322f, -0.98078528f},
    {0.0f, -1.0f},         {0.195090322f, -0.98078528f}, {0.382683432f, -0.923879533f}, {0.555570233f, -0.831469612f},
    {0.707106781f, -0.707106781f}, {0.831469612f, -0.555570233f}, {0.923879533f, -0.382683432f}, {0.98078528f, -0.195090322f},
};
#define STEP_C 0.99999969f  // cos and sin of 2 pi / 8000, the rotation per sample
#define STEP_S 0.00078539808f
#define BLOCK (SELFCAL_N / 32U)

// The tone is one period in the record: sum x e^(-j 2 pi n/8000); its image at 1/2 - 1/8000 cycles a sample is
// sum (-1)^n x e^(+j 2 pi n/8000). Which half comes first flips only the image's phase: internals.md "Self calibration".
void selfcal_analyse(const int8_t *x, struct selfcal_rec *r) {
    double sc = 0, ss = 0, sc2 = 0, ss2 = 0;
    int32_t sum = 0;
    int mn = 127, mx = -128;
    for (unsigned b = 0; b < 32U; b++) {
        float c = seed[b][0], s = seed[b][1];
        float a0 = 0, a1 = 0, a2 = 0, a3 = 0;
        for (unsigned i = 0; i < BLOCK; i++) {
            int v = x[b * BLOCK + i];
            float f = (float)v;
            float g = (i & 1U) ? -f : f;  // the block length is even, so n and i have the same parity
            a0 += f * c;
            a1 += f * s;
            a2 += g * c;
            a3 += g * s;
            sum += v;
            if (v < mn) mn = v;
            if (v > mx) mx = v;
            float nc = c * STEP_C - s * STEP_S;
            s = s * STEP_C + c * STEP_S;
            c = nc;
        }
        sc += (double)a0;
        ss += (double)a1;
        sc2 += (double)a2;
        ss2 += (double)a3;
    }
    double tone = sc * sc + ss * ss;
    r->mean = (float)sum / (float)SELFCAL_N;
    int32_t sum100 = 0;
    for (unsigned i = 0; i < SELFCAL_HUM_N; i++) sum100 += x[i];
    r->mean100 = (float)sum100 / (float)SELFCAL_HUM_N;
    r->pp = (int16_t)(mx - mn);
    r->clip = mx >= 127 || mn <= -127;
    r->power = tone > 0 ? (sc2 * sc2 + ss2 * ss2) / tone : 1.0;
    double a = tone;  // sqrt by Newton: no libm (as oscfmt.c)
    double q = a > 0 ? a / 2 + 1 : 0;
    for (int k = 0; k < 30 && q > 0; k++) q = (q + a / q) / 2;
    r->amp = (float)(2.0 * q / (double)SELFCAL_N);
}

// 10 log10 p in tenths of a dB: the exponent, and ln of the mantissa from the series of 2 atanh((m - 1) / (m + 1))
int selfcal_tenth_db(double p) {
    if (!(p > 1e-30)) return -3000;
    int e = 0;
    while (p >= 2.0) {
        p /= 2.0;
        e++;
    }
    while (p < 1.0) {
        p *= 2.0;
        e--;
    }
    double z = (p - 1.0) / (p + 1.0), z2 = z * z;
    double ln = 2.0 * z * (1.0 + z2 * (1.0 / 3 + z2 * (1.0 / 5 + z2 * (1.0 / 7 + z2 / 9))));
    double db = (ln + (double)e * 0.69314718056) * 43.429448190;  // 10 / ln 10, then tenths
    return (int)(db < 0 ? db - 0.5 : db + 0.5);
}

// ---- state ----

enum { P_RANGE, P_MEAS, P_READ };

static const struct selfcal_ops *ops;
static struct {
    enum selfcal_state state;
    enum selfcal_step step;
    enum selfcal_result result;
    uint8_t phase;
    int r;
    uint32_t wait_until;
    struct ilv_cal saved, work;
    bool began;
    char msg[112], title[24];
    int progress;
    // zero
    int16_t t[2], dprev[2];
    float s[2], mprev[2];
    bool fin[2], zchanged;
    uint8_t iter, zk, zn;  // the channel being read, the records read of it
    struct selfcal_rec zrec;
    float zsum, zlo, zhi;
    // image
    int cand, nev, k, k_need;
    float amp_ask;  // counts of the tone asked for at this range
    int ev_d[IMG_MAX_EVAL];
    double ev_p[IMG_MAX_EVAL], psum, asum;
} st;
static struct selfcal_report rep, run;  // what the stored trims came from; what this run has found so far
static uint32_t runs;                   // starts since power-on, refused ones included (SYST:CAL:STAT?)

static void failed(enum selfcal_result why) {
    st.state = SELFCAL_FAILED;
    st.result = why;
}

// ---- small text helpers (no printf in the firmware) ----

static void put(const char *s) {
    size_t n = strlen(st.msg);
    while (*s && n + 1 < sizeof st.msg) st.msg[n++] = *s++;
    st.msg[n] = 0;
}

static void put_int(long v) {
    char t[12];
    char *o = t + sizeof t - 1;
    unsigned long u = v < 0 ? 0UL - (unsigned long)v : (unsigned long)v;
    *o = 0;
    do {
        *--o = (char)('0' + u % 10);
        u /= 10;
    } while (u);
    if (v < 0) *--o = '-';
    put(o);
}

static void put_fixed(float v, int decimals) {  // 1.2, -0.35
    if (v < 0) {
        put("-");
        v = -v;
    }
    long scale = decimals == 2 ? 100 : 10;
    long q = (long)(v * (float)scale + 0.5f);
    put_int(q / scale);
    put(".");
    long f = q % scale;
    if (decimals == 2 && f < 10) put("0");
    put_int(f);
}

// "CH1 10mV: " at the head of a refusal
static void chan_head(int ch, int r) {
    st.msg[0] = 0;
    put("CH");
    put_int(ch);
    put(" ");
    put(ops->range_name(ops->ctx, r));
    put(": ");
}

static uint32_t settle(uint32_t ms) { return ops->settle(ops->ctx, ms); }
static float absf(float v) { return v < 0 ? -v : v; }
static int round_i(float v) { return (int)(v < 0 ? v - 0.5f : v + 0.5f); }
static int clamp_i(int v, int lim) { return v > lim ? lim : v < -lim ? -lim : v; }

static void new_title(const char *what, int r) {
    size_t n = 0;
    while (what[n] && n < sizeof st.title - 8) {
        st.title[n] = what[n];
        n++;
    }
    st.title[n] = 0;
    char *p = st.title + n;
    *p++ = ' ';
    if (r >= 9) *p++ = '1';
    *p++ = (char)('0' + (r + 1) % 10);
    *p++ = '/';
    *p++ = '1';
    *p++ = '0';
    *p = 0;
}

static void fail(enum selfcal_result why, const char *line1, const char *line2) {
    st.msg[0] = 0;
    put(line1);
    if (line2) {
        put("\n");
        put(line2);
    }
    failed(why);
}

// ---- finishing ----

static void finish_ok(void) {
    if (!ops->set_trims(ops->ctx, &st.work)) {
        fail(SELFCAL_R_HARDWARE, "Trims refused", 0);
        return;
    }
    rep = run;
    st.state = SELFCAL_DONE;
    st.result = SELFCAL_R_COMPLETE;
    st.progress = 1000;
}

static void leave(void) {  // after any end: the trims as they were unless it succeeded, then the settings back
    if (st.state != SELFCAL_DONE) ops->set_trims(ops->ctx, &st.saved);
    if (st.began) ops->end(ops->ctx);
    st.began = false;
}

void selfcal_init(const struct selfcal_ops *o) {
    ops = o;
    memset(&st, 0, sizeof st);
    memset(&rep, 0, sizeof rep);
    for (int i = 0; i < ILV_RANGES; i++) rep.r[i].db_before = rep.r[i].db_after = SELFCAL_NO_LEVEL;
}

FAST bool selfcal_active(void) { return st.state == SELFCAL_RUNNING; }
enum selfcal_state selfcal_state(void) { return st.state; }
enum selfcal_result selfcal_result(void) { return st.result; }
uint32_t selfcal_runs(void) { return runs; }
enum selfcal_step selfcal_step_now(void) { return st.step; }
int selfcal_progress(void) { return st.progress; }
const char *selfcal_title(void) { return st.title; }
const char *selfcal_message(void) { return st.msg; }
const struct selfcal_report *selfcal_report(void) { return &rep; }

long selfcal_offset_uv(int dac, float dac_per_count, unsigned range_mv) {
    return (long)((double)dac / (double)dac_per_count * (double)range_mv * 40.0);  // a count is range_mv / 25 mV
}

void selfcal_reset_trims(void) {
    struct ilv_cal c = *ops->trims(ops->ctx);
    for (int i = 0; i < ILV_RANGES; i++) {
        c.r[i].d5a = 0;
        c.r[i].zero[0] = c.r[i].zero[1] = 0;
    }
    ops->set_trims(ops->ctx, &c);
    memset(&rep, 0, sizeof rep);
    for (int i = 0; i < ILV_RANGES; i++) rep.r[i].db_before = rep.r[i].db_after = SELFCAL_NO_LEVEL;
}

void selfcal_cancel(void) {
    if (st.state != SELFCAL_RUNNING) return;
    st.state = SELFCAL_CANCELLED;
    st.result = SELFCAL_R_CANCELLED;
    st.msg[0] = 0;
    put("Canceled\nSettings and trims as before");
    leave();
}

bool selfcal_start(enum selfcal_step step, uint32_t now) {
    if (st.state == SELFCAL_RUNNING) return false;
    runs++;
    st.state = SELFCAL_IDLE;
    st.result = SELFCAL_R_RUN;
    st.step = step;
    st.msg[0] = 0;
    st.saved = *ops->trims(ops->ctx);
    st.work = st.saved;
    char why[sizeof st.msg];
    why[0] = 0;
    if (!ops->begin(ops->ctx, step, why, sizeof why)) {
        st.msg[0] = 0;
        put(why[0] ? why : "Cannot start");
        failed(SELFCAL_R_BUSY);
        return false;
    }
    run = rep;  // this step's results are replaced as it goes, the other step's stay
    for (int i = 0; i < ILV_RANGES; i++) {
        struct selfcal_range *o = &run.r[i];
        if (step == SELFCAL_ZERO) {
            o->zero[0] = o->zero[1] = o->left_cc[0] = o->left_cc[1] = 0;
            o->flags &= (uint8_t)~SCR_ZERO;
        } else {
            o->d5a = 0;
            o->db_before = o->db_after = SELFCAL_NO_LEVEL;
            o->flags &= (uint8_t)~(SCR_IMAGE | SCR_COPIED | SCR_LIMIT);
        }
    }
    st.began = true;
    if (step == SELFCAL_ZERO) {  // measured from stock's registers: an earlier, wrong trim cannot make it refuse
        for (int i = 0; i < ILV_RANGES; i++) st.work.r[i].zero[0] = st.work.r[i].zero[1] = 0;
        ops->set_trims(ops->ctx, &st.work);
    }
    st.state = SELFCAL_RUNNING;
    st.phase = P_RANGE;
    st.r = 0;
    st.wait_until = now;
    st.progress = 0;
    new_title(step == SELFCAL_ZERO ? "Zero offset" : "Image trim", 0);
    return true;
}

// ---- step 1: zero ----

static void zero_range_start(void) {
    int r = st.r;
    if (!ops->set_range(ops->ctx, r)) {
        fail(SELFCAL_R_HARDWARE, "Range change failed", 0);
        return;
    }
    for (int k = 0; k < 2; k++) {
        st.t[k] = st.work.r[r].zero[k];
        st.s[k] = ops->dac_per_count(ops->ctx, k + 1, r);
        st.fin[k] = false;
        st.dprev[k] = 0;
        st.mprev[k] = 0;
    }
    st.iter = 0;
    st.zk = st.zn = 0;
    st.zchanged = false;
    st.phase = P_MEAS;
}

// One channel's reading at this range: refuse what is not an open input, else correct or accept it
static bool zero_channel(int k, const struct selfcal_rec *rec, float spread, bool *changed) {
    int r = st.r;
    struct selfcal_range *o = &run.r[r];
    float m = rec->mean100;
    int max_pp = r < ZERO_HUM_RANGES ? ZERO_HUM_PP : ZERO_QUIET_PP;
    o->noise_pp[k] = (uint8_t)(rec->pp > 255 ? 255 : rec->pp);
    if (rec->clip || rec->pp > max_pp || spread > ZERO_HUM_SPREAD) {
        chan_head(k + 1, r);
        put(rec->clip ? "input clips" : "signal on the input");
        put("\n(");
        put_int(rec->pp);
        put(" counts peak-peak");
        if (spread > ZERO_HUM_SPREAD) put(", unsteady");
        put(")\nDisconnect it and retry");
        failed(SELFCAL_R_INPUT);
        return false;
    }
    if (absf(m) > ZERO_MAX_OFF) {
        chan_head(k + 1, r);
        put("input is not at 0 V\n(reads ");
        put_fixed(m, 1);
        put(" counts)\nDisconnect it and retry");
        failed(SELFCAL_R_INPUT);
        return false;
    }
    if (st.dprev[k]) {  // the DAC's real size, from what the last correction did
        float dm = st.mprev[k] - m;
        if (absf(dm) >= 1.0f) {
            float ns = (float)st.dprev[k] / dm;
            float s0 = ops->dac_per_count(ops->ctx, k + 1, r);
            if (ns < 0) {
                chan_head(k + 1, r);
                put("the trim moves the\nreading the wrong way");
                failed(SELFCAL_R_HARDWARE);
                return false;
            }
            st.s[k] = ns < 0.5f * s0 ? 0.5f * s0 : ns > 2 * s0 ? 2 * s0 : ns;
        }
    }
    int d = round_i(m * st.s[k]);
    if (absf(m) <= ZERO_TOL || d == 0 || st.iter >= ZERO_MAX_ITER) {
        if (absf(m) > ZERO_FAIL) {
            chan_head(k + 1, r);
            put("the offset does not settle\n(");
            put_fixed(m, 1);
            put(" counts left)");
            failed(SELFCAL_R_HARDWARE);
            return false;
        }
        st.fin[k] = true;
        o->zero[k] = st.t[k];
        o->left_cc[k] = (int16_t)round_i(m * 100.0f);
        st.work.r[r].zero[k] = st.t[k];
        return true;
    }
    int nt = st.t[k] + d;
    if (nt > ILV_ZERO_MAX || nt < -ILV_ZERO_MAX) {
        chan_head(k + 1, r);
        put("the offset is beyond the\ntrim's range");
        failed(SELFCAL_R_HARDWARE);
        return false;
    }
    st.t[k] = (int16_t)nt;
    st.work.r[r].zero[k] = st.t[k];
    st.dprev[k] = (int16_t)d;
    st.mprev[k] = m;
    *changed = true;
    return true;
}

// One record per call. A read restarts the acquisition, so the next record is waited for (FRESH_MS: over two 160 ms
// records), and a noisy one (hum, a signal) is read twice more, the three agreeing on the mean. Each is judged alone.
static void zero_measure(uint32_t now) {
    while (st.zk < 2 && st.fin[st.zk]) st.zk++;
    if (st.zk < 2) {
        int k = st.zk;
        if (!ops->ready(ops->ctx)) return;
        const int8_t *x = ops->read(ops->ctx, k + 1);
        if (!x) {
            fail(SELFCAL_R_TIMEOUT, "No record from the scope", 0);
            return;
        }
        struct selfcal_rec rec;
        selfcal_analyse(x, &rec);
        st.wait_until = now + settle(FRESH_MS);
        bool bad = rec.clip || rec.pp > ZERO_HUM_PP;
        if (st.zn == 0 || bad) {
            st.zrec = rec;
            st.zsum = st.zlo = st.zhi = rec.mean100;
            st.zn = 1;
        } else {
            st.zsum += rec.mean100;
            st.zlo = rec.mean100 < st.zlo ? rec.mean100 : st.zlo;
            st.zhi = rec.mean100 > st.zhi ? rec.mean100 : st.zhi;
            if (rec.pp > st.zrec.pp) st.zrec.pp = rec.pp;
            st.zn++;
        }
        if (!bad && st.zrec.pp > ZERO_QUIET_PP && st.zn < 3) return;  // noisy: two more records
        float spread = st.zn > 1 ? st.zhi - st.zlo : 0.0f;
        if (st.zn > 1) st.zrec.mean100 = st.zsum / (float)st.zn;
        st.zn = 0;
        if (!zero_channel(k, &st.zrec, spread, &st.zchanged)) return;
        st.zk++;
        return;
    }
    st.zk = 0;
    if (st.zchanged) {
        st.zchanged = false;
        st.iter++;
        if (!ops->set_trims(ops->ctx, &st.work)) {
            fail(SELFCAL_R_HARDWARE, "Trim refused", 0);
            return;
        }
        st.wait_until = now + settle(TRIM_MS);
        return;
    }
    run.r[st.r].flags |= SCR_ZERO;
    st.r++;
    if (st.r >= ILV_RANGES) {
        run.zero_done = true;
        st.msg[0] = 0;
        float worst = 0;
        for (int i = 0; i < ILV_RANGES; i++) {
            for (int k = 0; k < 2; k++) {
                float l = absf((float)run.r[i].left_cc[k] / 100.0f);
                if (l > worst) worst = l;
            }
        }
        put("Zero offsets stored\nlargest reading left ");
        put_fixed(worst, 2);
        put(" counts");
        finish_ok();
        return;
    }
    new_title("Zero offset", st.r);
    st.phase = P_RANGE;
    st.wait_until = now;
}

// ---- step 2: image ----

// Quadratic least squares through the evaluated points, and its vertex in d5a steps; false without a minimum
static bool vertex(double *v) {
    double s0 = 0, s1 = 0, s2 = 0, s3 = 0, s4 = 0, t0 = 0, t1 = 0, t2 = 0;
    for (int i = 0; i < st.nev; i++) {
        double x = (double)st.ev_d[i] / IMG_STEP, y = st.ev_p[i];
        s0 += 1;
        s1 += x;
        s2 += x * x;
        s3 += x * x * x;
        s4 += x * x * x * x;
        t0 += y;
        t1 += x * y;
        t2 += x * x * y;
    }
    // [s4 s3 s2; s3 s2 s1; s2 s1 s0] [a b c] = [t2 t1 t0]
    double det = s4 * (s2 * s0 - s1 * s1) - s3 * (s3 * s0 - s1 * s2) + s2 * (s3 * s1 - s2 * s2);
    if (det == 0) return false;
    double da = t2 * (s2 * s0 - s1 * s1) - s3 * (t1 * s0 - s1 * t0) + s2 * (t1 * s1 - s2 * t0);
    double db = s4 * (t1 * s0 - s1 * t0) - t2 * (s3 * s0 - s1 * s2) + s2 * (s3 * t0 - t1 * s2);
    double a = da / det, b = db / det;
    if (!(a > 0)) return false;
    *v = -b / (2 * a) * IMG_STEP;
    return true;
}

static bool evaluated(int d) {
    for (int i = 0; i < st.nev; i++) {
        if (st.ev_d[i] == d) return true;
    }
    return false;
}

// The next d5a to measure at this range, or false when it has the answer
static bool image_next(void) {
    static const int first[3] = {-IMG_STEP, 0, IMG_STEP};
    if (st.nev < 3) {
        st.cand = first[st.nev];
        return true;
    }
    double v;
    if (st.nev >= IMG_MAX_EVAL || !vertex(&v)) return false;
    int d = clamp_i(round_i((float)v), ILV_D5A_MAX);
    if (evaluated(d)) return false;
    st.cand = d;
    return true;
}

static void image_range_done(void) {
    int r = st.r, best = 0;
    for (int i = 1; i < st.nev; i++) {
        if (st.ev_p[i] < st.ev_p[best]) best = i;
    }
    int zero_i = 0;
    for (int i = 0; i < st.nev; i++) {
        if (st.ev_d[i] == 0) zero_i = i;
    }
    struct selfcal_range *o = &run.r[r];
    o->d5a = (int8_t)st.ev_d[best];
    o->db_before = (int16_t)selfcal_tenth_db(st.ev_p[zero_i]);
    o->db_after = (int16_t)selfcal_tenth_db(st.ev_p[best]);
    o->flags |= SCR_IMAGE | (st.ev_d[best] == ILV_D5A_MAX || st.ev_d[best] == -ILV_D5A_MAX ? SCR_LIMIT : 0);
    st.work.r[r].d5a = o->d5a;
}

// Ranges without a usable tone take the nearest measured range's trim (a tie: the lower, the more sensitive range)
static bool image_fill(void) {
    bool any = false;
    for (int i = 0; i < ILV_RANGES; i++) any = any || (run.r[i].flags & SCR_IMAGE);
    if (!any) return false;
    for (int i = 0; i < ILV_RANGES; i++) {
        if (run.r[i].flags & SCR_IMAGE) continue;
        int best = -1;
        for (int j = 0; j < ILV_RANGES; j++) {
            if (!(run.r[j].flags & SCR_IMAGE)) continue;
            int dj = j > i ? j - i : i - j, db = best < 0 ? 0 : (best > i ? best - i : i - best);
            if (best < 0 || dj < db) best = j;
        }
        run.r[i].d5a = run.r[best].d5a;
        run.r[i].flags |= SCR_COPIED | (run.r[best].flags & SCR_LIMIT);
        st.work.r[i].d5a = run.r[i].d5a;
    }
    return true;
}

static void image_summary(void) {
    int measured = 0, worst = -3000;
    for (int i = 0; i < ILV_RANGES; i++) {
        if (run.r[i].flags & SCR_IMAGE) {
            measured++;
            if (run.r[i].db_after > worst) worst = run.r[i].db_after;
        }
    }
    st.msg[0] = 0;
    put("Image trims stored\n");
    put_int(measured);
    put(" ranges measured, ");
    put_int(ILV_RANGES - measured);
    put(" copied\nworst image ");
    put_fixed((float)worst / 10.0f, 1);
    put(" dB");
}

static void image_next_range(uint32_t now) {
    st.r++;
    if (st.r >= ILV_RANGES) {
        if (!image_fill()) {
            fail(SELFCAL_R_INPUT, "No range gave a tone of 20\ncounts: raise the generator", "or check the cable");
            return;
        }
        run.image_done = true;
        image_summary();
        finish_ok();
        return;
    }
    new_title("Image trim", st.r);
    st.phase = P_RANGE;
    st.wait_until = now;
}

static void image_range_start(void) {
    int r = st.r;
    unsigned mv = ops->range_mv(ops->ctx, r);
    int amp = (int)((float)mv * IMG_DIV);
    amp = amp < GEN_AMP_MIN_MV ? GEN_AMP_MIN_MV : amp > GEN_AMP_MAX_MV ? GEN_AMP_MAX_MV : amp;
    st.amp_ask = (float)amp * 12.5f / (float)mv;  // counts of amplitude: amp/2 volts over a count of mv/25
    if (!ops->set_range(ops->ctx, r) || !ops->gen_amp(ops->ctx, amp)) {
        fail(SELFCAL_R_HARDWARE, "Range or generator change", "failed");
        return;
    }
    st.nev = 0;
    st.psum = st.asum = 0;
    st.k = 0;
    st.k_need = 0;
    image_next();
    st.work.r[r].d5a = (int8_t)st.cand;
    ops->set_trims(ops->ctx, &st.work);
    st.phase = P_READ;
}

static void image_read(uint32_t now) {
    if (!ops->ready(ops->ctx)) return;
    const int8_t *x = ops->read(ops->ctx, 1);
    if (!x) {
        fail(SELFCAL_R_TIMEOUT, "No record from the scope", 0);
        return;
    }
    struct selfcal_rec rec;
    selfcal_analyse(x, &rec);
    int r = st.r;
    if (rec.clip) {
        chan_head(1, r);
        put("the signal clips\nLower the generator or the\nload on the cable");
        failed(SELFCAL_R_INPUT);
        return;
    }
    if (st.nev == 0 && st.k == 0) {  // the first record at this range decides whether it is worth measuring
        if (st.amp_ask >= IMG_EXPECT_MIN && rec.amp < IMG_NO_SIGNAL * st.amp_ask) {
            chan_head(1, r);
            put("no signal\nConnect Gen Out to CH1");
            failed(SELFCAL_R_INPUT);
            return;
        }
        if (rec.amp < IMG_MIN_AMP) {  // too weak for the image: this range takes a neighbour's trim
            st.work.r[r].d5a = 0;
            image_next_range(now);
            return;
        }
        st.k_need = rec.amp < IMG_STRONG_AMP ? IMG_REC_WEAK : IMG_REC_STRONG;
    }
    st.psum += rec.power;
    st.asum += (double)rec.amp;
    st.progress = (r * 1000 + (st.nev * 150 + st.k * 150 / (int)st.k_need)) / ILV_RANGES;
    st.wait_until = now + settle(D5A_MS);  // a read restarts the acquisition
    if (++st.k < st.k_need) return;
    st.ev_d[st.nev] = st.cand;
    st.ev_p[st.nev] = st.psum / st.k;
    st.nev++;
    st.psum = st.asum = 0;
    st.k = 0;
    if (image_next()) {
        st.work.r[r].d5a = (int8_t)st.cand;
        ops->set_trims(ops->ctx, &st.work);
        st.wait_until = now + settle(D5A_MS);
        return;
    }
    image_range_done();
    image_next_range(now);
}

// ---- the poll ----

bool selfcal_poll(uint32_t now) {
    if (st.state != SELFCAL_RUNNING) return false;
    if ((int32_t)(now - st.wait_until) < 0) return false;
    if (st.step == SELFCAL_ZERO) {
        if (st.phase == P_RANGE) {
            zero_range_start();
            st.wait_until = now + settle(RANGE_MS);
        } else {
            zero_measure(now);
        }
        if (st.state == SELFCAL_RUNNING) st.progress = (st.r * 1000 + (st.phase == P_MEAS ? 300 + st.iter * 120 : 0)) / ILV_RANGES;
    } else {
        if (st.phase == P_RANGE) {
            image_range_start();
            st.wait_until = now + settle(RANGE_MS);
        } else {
            image_read(now);
        }
    }
    if (st.state == SELFCAL_RUNNING) return false;
    leave();
    return true;
}
