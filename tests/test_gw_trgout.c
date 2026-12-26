// Trigger out and the generator's cycle as the trigger's source (trigout.c, gen.c, scope.c, scope_hw_fh.c) on our gateware's
// Verilated core, on the quick model: each trigger's pulse on the compensation terminal and on Gen Out's DAC, its width,
// both ways round, the generator's cycle there, records that stand still on it, and an image without any of it.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "decode_scpi.h"
#include "deepread.h"
#include "gen.h"
#include "gen_scpi.h"
#include "gw_model.h"
#include "keyev.h"
#include "keys.h"
#include "modes.h"
#include "osc_scpi.h"
#include "scope.h"
#include "scope_hw.h"
#include "res.h"
#include "scope_priv.h"
#include "scpi.h"
#include "sertrig.h"
#include "trigout.h"
#include "usb.h"
#include "zoyi_scpi.h"

uint8_t rec_image[0x674];  // zeroed: scope.c's fallbacks
static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static bool older;  // FEATURES reads without trigger out
uint16_t fpga_read(uint8_t index) { return index == 0x0F && older ? gw_read(index) & 0xFFU : gw_read(index); }
void fpga_write(uint8_t index, uint16_t value) {
    if (older) CHECK((index < 0x3C || index > 0x3E) && !(index == 0x30 && (value & 8)) && !(index == 0x8B && value == 5));
    gw_write(index, value);
}
static uint32_t skew;  // a ramp's seconds, not simulated
uint32_t board_millis(void) { return gw_millis() + skew; }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("  log: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

// What the SCPI layer (bench) needs around it, as test_gw_scpi.c has it
bool res_acq_may_hold(void) { return true; }
uint16_t keys_code(void) { return KEYS_IDLE; }
void sertrig_poll(void) {}
void uart_link_poll(void) { gw_run_us(10); }
enum app_mode modes_current(void) { return MODE_SCOPE; }
bool modes_set(enum app_mode m, uint32_t now) {
    (void)now;
    return m == MODE_SCOPE;
}
void modes_scope_run(bool run) { scope_run(run); }
bool usb_tx_busy(void) { return false; }
bool decode_scpi_ready(void) { return true; }
void decode_scpi_register(void) {}
void dlog_app_register(void) {}
void mb_register(void) {}
int keyev_by_name(const char *n) {
    (void)n;
    return 0;
}

static double gap = 20001.3;  // clocks between the bursts on CH1, 800 long
static bool hold_probe;

static void adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user;
    double d = fmod((double)clock, gap);
    double v = d < 8 ? -40 + 10 * d : d < 800 ? 40 : d < 808 ? 40 - 10 * (d - 800) : -40;
    if (hold_probe) {  // Gen Out on CH1, through the DAC
        struct gw_pins p;
        gw_get_pins(&p);
        v = ((int)(p.dac & 0x3FFF) - 8192) / 40.0;
    }
    s->a_rise = s->a_fall = s->b_rise = s->b_fall = (uint8_t)(int8_t)lround(v);
}

static void w16(unsigned at, int v) { rec_image[at] = (uint8_t)v, rec_image[at + 1] = (uint8_t)(v >> 8); }
static void w32(unsigned at, int v) { w16(at, v), w16(at + 2, v >> 16); }

static void boot(void) {
    memcpy(rec_image, "HDS25S", 6);  // a generator's calibration, the scope's fallbacks
    memcpy(rec_image + 0x3C, "HDS2-25-2S_1", 12);
    rec_image[0x7E] = 1;
    w16(0x46A, 1), w16(0x46C, 0x0A8C);
    w16(0x476, 100), w16(0x478, 500), w16(0x47A, 5000), w16(0x47C, 25000);
    w32(0x4A0, -2500), w32(0x4A4, 20000 + 12500), w32(0x4A8, 2500), w32(0x4AC, 20000 - 12500);
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {}
    trigout_lost();  // a fresh model, as gwfault.c tells it after a reset: TRIG_OUT is 0 again
    sc.ch1.range = 6, sc.ch1.uv = 1000000;
    sc.ch2.range = 3, sc.ch2.uv = 100000;
    scope_init();
    gen_set_group(scope_gen_group());
    gen_init();
    gw_adc_source(adc, NULL);
    scope_set_range_ch(1, 4);
    scope_settled();
    scope_set_probe(1, 1);
    scope_set_trigger_uv(0);
    scope_set_timebase(4);  // 100 ns/div
    scope_set_sweep(SCOPE_SWEEP_NORMAL);
}

// Highs of Gen Out (the DAC past its middle) or of the terminal over n clocks: rises, and the length of the last whole
// one. The board inverts E4 on its way to the terminal (bench, 2026-12-20). Captures follow by themselves meanwhile
struct seen { unsigned rises, high; };
static struct seen watch(uint64_t n, bool gen) {
    for (uint64_t end = gw_clocks() + 20000; gw_clocks() < end;) scope_poll(), gen_poll(), trigout_poll();
    struct seen s = {0};
    unsigned len = 0;
    bool was = true, whole = false;
    while (n--) {
        gw_run_clocks(1);
        struct gw_pins p;
        gw_get_pins(&p);
        bool now = gen ? p.dac > 0x2000 : !p.probe_comp;
        if (now && !was) s.rises++, len = 0, whole = true;
        if (now) len++;
        else if (was && whole) s.high = len;
        was = now;
    }
    return s;
}

static void terminal(void) {
    boot();
    CHECK(scope_can_trgout() && trigout() == TRIGOUT_OFF);
    struct seen s = watch(300000, false);  // 1 kHz: 62500 clocks high
    CHECK(s.rises >= 2 && s.rises <= 3);
    CHECK(trigout_set(TRIGOUT_COMP) == TRIGOUT_OK);
    static const uint32_t widths[] = {1000, 8, 20000};
    for (unsigned i = 0; i < 3; i++) {
        CHECK(trigout_set_width(widths[i]));
        s = watch(400000, false);
        printf("%u ns: %u pulses in 400000 clocks, %u clocks long\n", (unsigned)widths[i], s.rises, s.high);
        CHECK(s.rises >= 19 && s.rises <= 20 && s.high == widths[i] / 8);  // one a trigger: each burst's
    }
    CHECK(trigout_set_width(1000) && trigout_set_inverted(true) == TRIGOUT_OK);
    s = watch(400000, false);
    CHECK(s.rises >= 19 && s.rises <= 20 && s.high > 19000);
    scope_run(false);  // no triggers, no pulses
    CHECK(watch(100000, false).rises == 0);
    CHECK(trigout_set_inverted(false) == TRIGOUT_OK && trigout_set_wave(true));
    CHECK(watch(50000, false).rises == 0);  // the generator off: low
    CHECK(gen_set_freq(25000) && gen_load(GEN_SINE, true));
    s = watch(100000, false);
    CHECK(s.rises == 20 && s.high >= 2495 && s.high <= 2505);
    CHECK(gen_load(GEN_ARB, true));  // a stair: by the phase
    trigout_poll();
    CHECK(fpga_read(0x3C) == 10);
    s = watch(100000, false);
    CHECK(s.rises == 20 && s.high >= 2499 && s.high <= 2501);
    gen_output(false);
    trigout_end();
    CHECK(fpga_read(0x3C) == 0 && watch(300000, false).rises >= 2);
}

static void ramp_over(void) {
    for (unsigned k = 0; k < 2000 && gen_ramping(); k++) gw_run_clocks(50), skew += 5, gen_poll();
    CHECK(!gen_ramping());
}

static void gen_out(void) {
    boot();
    gen_output(true);
    CHECK(trigout_set(TRIGOUT_GEN) == TRIGOUT_ON);
    gen_output(false);
    CHECK(trigout_set(TRIGOUT_GEN) == TRIGOUT_OK && !gen_is_on());
    struct gw_pins p;
    gw_get_pins(&p);
    CHECK(p.gen_off);
    watch(40000, true);
    gw_get_pins(&p);
    CHECK(p.gen_off);  // triggers, a run and a stop don't switch it on
    gen_output(true);
    ramp_over();
    gw_get_pins(&p);
    CHECK(gen_is_on() && !p.gen_off && fpga_read(0x5B) == 16500 && fpga_read(0x8B) == 5);
    struct seen s = watch(400000, true);
    trigout_set(TRIGOUT_OFF);  // off and given back
    ramp_over();
    printf("Gen Out: %u pulses in 400000 clocks, %u clocks long\n", s.rises, s.high);
    CHECK(s.rises >= 19 && s.rises <= 20 && s.high == 625);
    trigout_end();
    gw_get_pins(&p);
    CHECK(p.gen_off && !gen_is_on() && fpga_read(0x8B) == 0 && fpga_read(0x5B) != 16500);
    CHECK(watch(1000, true).rises == 0);
}

// Gen Out on CH1, triggered on the generator's cycle and not on CH1's level, which it never reaches
static void source(void) {
    boot();
    hold_probe = true;
    CHECK(gen_set_freq(125e6 / 500) && gen_set_amplitude(5000) && gen_load(GEN_SINE, true));
    scope_set_trigger_uv(700000);
    CHECK(trigout_source_gen() == TRIGOUT_OK && (fpga_read(0x30) & 0xF) == 8 && fpga_read(0x31) == 0 && fpga_read(0x3E) == 22);
    struct scope_trigger t;
    scope_trigger(&t);
    CHECK(t.gen && t.source == 1 && t.level_uv > 600000);
    CHECK(!scope_set_trig_kind(SCOPE_TK_PULSE) && scope_set_trig_kind(SCOPE_TK_NTH) && scope_set_trig_kind(SCOPE_TK_EDGE));
    int8_t first[64], rec[64];
    for (unsigned k = 0; k < 8; k++) {
        bool fall = k >= 4;
        if (k == 4) CHECK(scope_set_edge(SCOPE_EDGE_FALL));
        scope_set_sweep(SCOPE_SWEEP_SINGLE);
        uint64_t end = gw_time_ns() + 60000000U;
        struct scope_info si;
        do scope_poll(), scope_info(&si);
        while (si.running && gw_time_ns() < end);
        struct scope_window w;
        scope_window(&w);
        CHECK(!si.running && deep_read_at(1, rec, (uint32_t)w.trig, 64) == 64);
        if (k % 4 == 0) memcpy(first, rec, sizeof first);
        int off = 0;
        for (unsigned i = 0; i < 64; i++) off = abs(rec[i] - first[i]) > off ? abs(rec[i] - first[i]) : off;
        if (k % 4 == 0) printf("%s: at the trigger %d, 50 samples later %d\n", fall ? "falling" : "rising", rec[0], rec[50]);
        CHECK(off <= 2 && (fall ? rec[50] < rec[0] : rec[50] > rec[0]));
    }
    // With Gen Out lent there is no cycle, so neither while the other is
    gen_output(false);
    CHECK(trigout_set(TRIGOUT_GEN) == TRIGOUT_BOTH && scope_set_source(1));
    scope_trigger(&t);
    CHECK(!t.gen && !(fpga_read(0x30) & 8) && fpga_read(0x31) != 0);
    CHECK(trigout_set(TRIGOUT_GEN) == TRIGOUT_OK && trigout_source_gen() == TRIGOUT_BOTH);
    trigout_end();
    hold_probe = false;
}

// gw_bench.py trgout's sequence through the SCPI parser (menu_scpi.c's TRIG:OUTP and ACQ rows called as it does): both
// channels at 1 us/div in Normal, CH1 on Gen Out (here the DAC past its middle), CH2 on the terminal. The trigger on CH2
// with Gen Out lent, then on the generator's 1 kHz pulse with the pulse on the terminal, both ways round
static void bench_adc(void *user, uint64_t clock, struct gw_adc *s) {
    (void)user, (void)clock;
    struct gw_pins p;
    gw_get_pins(&p);
    int8_t a = p.dac > 0x2000 ? 100 : -100, b = !p.probe_comp ? 100 : -100;
    s->a_rise = s->a_fall = (uint8_t)a;
    s->b_rise = s->b_fall = (uint8_t)b;
}

static uint16_t records_over(uint64_t n) {
    uint16_t r = fpga_read(0x19);
    for (uint64_t end = gw_clocks() + n; gw_clocks() < end;) gw_run_clocks(200), scope_poll(), gen_poll(), trigout_poll();
    return (uint16_t)(fpga_read(0x19) - r);
}

static void scpi(const char *line) {
    static char tb[512], lb[SCPI_LINE_MAX + 1];
    if (!strncmp(line, "ACQ:", 4)) {
        CHECK(!strcmp(line, "ACQ:MODE RTIM") ? scope_set_segments(false)
                                              : scope_set_acq(strcmp(line, "ACQ:TYPE PEAK") ? SCOPE_ACQ_SAMPLE : SCOPE_ACQ_PEAK));
    } else {
        scpi_out_t out = {.buf = tb, .cap = sizeof tb};
        strcpy(lb, line);
        scpi_execute(lb, strlen(lb), &out);
        int e = scpi_error_pop();
        if (e) printf("  %s: error %d\n", line, e);
        CHECK(e == 0);
    }
    records_over(2000);
}

static void scpis(const char *const *lines) {
    for (; *lines; lines++) scpi(*lines);
}

static void bench(void) {
    boot();
    scpi_init("SER", "1");
    static uint32_t inject;
    zoyi_scpi_register("0", &inject);
    osc_scpi_register();
    gen_scpi_register();
    gw_adc_source(bench_adc, NULL);
    static const char *const setup[] = {"OUTP OFF", "ACQ:MODE RTIM", "ACQ:MDEP 8000", "TIM:OFFS 0", "TRIG:MODE EDGE",
        "TRIG:COUP DC", "TRIG:HOLD 0", "TRIG:EDGE:SOUR CHAN1", "TRIG:EDGE:SLOP POS", "WAV:STAR 1", "WAV:STOP 8000",
        "OUTP:LOAD INF", "CHAN1:DISP 1", "CHAN1:PROB 1", "CHAN1:COUP DC", "CHAN1:SCAL 0.5", "CHAN1:OFFS -1.5",
        "CHAN2:DISP 1", "CHAN2:PROB 1", "CHAN2:COUP DC", "CHAN2:SCAL 0.5", "CHAN2:OFFS -1.5", "CHAN2:DISP 0",
        // gen_out's last steps: rolling in peak detect, stopped, the generator's sine on and off
        "ACQ:TYPE PEAK", "ACQ:ROLL FORC", "TIM:SCAL 0.05", "TRIG:SWE AUTO", "RUN", "STOP", "TRIG:EDGE:SOUR CHAN1",
        "SOUR:FUNC SIN", "SOUR:FREQ 1000", "SOUR:VOLT 1", "SOUR:VOLT:OFFS 1", "OUTP ON", "OUTP OFF", "CHAN2:DISP 1",
        // terminal(): square()
        "TRIG:EDGE:SOUR CHAN2", "TRIG:EDGE:LEV 1.5", "TRIG:SWE AUTO", "ACQ:TYPE NORM", "ACQ:ROLL ON", "TIM:SCAL 5e-4",
        "RUN", NULL};
    scpis(setup);
    // Gen Out lent and on, the trigger on the terminal's 1 kHz
    CHECK(trigout_set_level(2) == TRIGOUT_OK && trigout_set_inverted(false) == TRIGOUT_OK && trigout_set_width(1000));
    CHECK(trigout_set(TRIGOUT_GEN) == TRIGOUT_OK);
    static const char *const lent[] = {"OUTP ON", "TIM:SCAL 1e-6", "TRIG:SWE NORM", NULL};
    scpis(lent);
    ramp_over();
    uint16_t got = records_over(400000);
    printf("Gen Out lent, the trigger on CH2: %u records in 3.2 ms, ACQ_STATUS %04X\n", got, fpga_read(0x1A));
    CHECK(got >= 2);
    struct seen s = watch(400000, true);
    printf("  Gen Out: %u pulses, %u clocks long\n", s.rises, s.high);
    CHECK(s.rises >= 2 && s.high == 125);
    // The terminal's pulse after the generator's edge on CH1: a high pulse, or with POL NEG a low one, at its width
    scpi("OUTP OFF");
    CHECK(trigout_set(TRIGOUT_COMP) == TRIGOUT_OK && trigout_set_wave(false));  // SIGN TRIG
    static const char *const term[] = {"SOUR:FUNC PULS", "SOUR:PULS:DCYC 50", "SOUR:FREQ 1000", "SOUR:VOLT 2",
        "SOUR:VOLT:OFFS 1", "OUTP ON", "TRIG:EDGE:SOUR CHAN1", "TRIG:EDGE:LEV 1", NULL};
    scpis(term);
    ramp_over();
    CHECK(trigout_set_inverted(false) == TRIGOUT_OK);
    s = watch(400000, false);
    printf("  the terminal: %u pulses, %u clocks high\n", s.rises, s.high);
    CHECK(s.rises >= 2 && s.high == 125);
    CHECK(trigout_set_inverted(true) == TRIGOUT_OK);
    records_over(20000);
    unsigned lows = 0, low = 0, len = 0;
    bool was = false;
    for (uint64_t n = 400000; n--;) {
        gw_run_clocks(1);
        struct gw_pins p;
        gw_get_pins(&p);
        bool l = p.probe_comp;  // the terminal low
        if (l && !was) lows++, len = 0;
        if (l) len++;
        else if (was) low = len;
        was = l;
    }
    printf("  the terminal, inverted: %u pulses, %u clocks low\n", lows, low);
    CHECK(lows >= 2 && lows <= 4 && low == 125);
    trigout_end();
    gen_output(false);
}

static void older_image(void) {
    boot();
    CHECK(trigout_source_gen() == TRIGOUT_OK);
    fpga_write(0x30, 0);
    older = true;
    scope_restore();
    struct scope_trigger t;
    scope_trigger(&t);
    CHECK(!t.gen && !scope_can_trgout() && trigout_set(TRIGOUT_COMP) == TRIGOUT_NONE && trigout_set(TRIGOUT_GEN) == TRIGOUT_NONE);
    CHECK(trigout_source_gen() == TRIGOUT_NONE && trigout_set(TRIGOUT_OFF) == TRIGOUT_NONE && !trigout_set_width(80));
    trigout_poll();
    gen_output(true);
    CHECK(gen_is_on());
    gen_output(false);
    older = false;
}

int main(int argc, char **argv) {
    static const struct {
        const char *name;
        void (*run)(void);
    } parts[] = {{"terminal", terminal}, {"gen_out", gen_out}, {"source", source}, {"older", older_image}, {"bench", bench}};
    unsigned ran = 0;
    for (unsigned i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        bool want = argc < 2;
        for (int k = 1; k < argc; k++) want = want || !strcmp(argv[k], parts[i].name);
        if (!want) continue;
        ran++;
        parts[i].run();
        CHECK(gw_bus_errors() == 0);
        gw_close();
    }
    CHECK(ran == (argc < 2 ? sizeof parts / sizeof parts[0] : (unsigned)argc - 1U));
    printf("gw_trgout: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
