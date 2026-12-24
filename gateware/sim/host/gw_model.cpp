// The C side of the Verilated fh_host (gw_model.h): the MCU's bus pin by pin as sim/tb/mcu_bus.v drives it, the
// clock, the ADC's bytes, and a panel that rebuilds the picture as sim/models/panel_model.v does.
#include "gw_model.h"

#include <memory>
#include <utility>
#include <vector>

#include "Vfh_host.h"
#include "verilated.h"

namespace {

// fpga.c's EXMC timing in ps, as mcu_bus.v has it: mode 1 at 120 MHz, the hold and data setup at the datasheet's worst
constexpr int64_t SETUP = 41700, STROBE = 75000, HOLD = 7300, GAP = 16700, READ = 141700;
constexpr int64_t SAMPLE = 32200 + 15000;  // the MCU's data setup, and the 15 ns from our register to the pads
constexpr int64_t CLOCK = 8000;
constexpr uint32_t MS = GW_MS_CLOCKS;  // fh_host's: clocks a millisecond of the MCU's, 125,000 but in the quick model
constexpr uint8_t ACQ_WAIT = 0x16;     // Auto's wait, two registers, in clocks: the quick model's MCU ms are shorter
constexpr uint32_t PIXELS = 320 * 240;

struct Model {
    std::unique_ptr<VerilatedContext> ctx;
    std::unique_ptr<Vfh_host> top;
    uint64_t clocks = 0, reset_clocks = 0, lock_at = 0;  // reset until, the lock back at
    int64_t now = 0, edge = CLOCK;  // ps: the present, the next rising edge
    uint32_t noise = 0;             // what the lines carry outside an access
    bool watch = false;             // a read's answer is taken: it must hold until NOE rises
    uint16_t sampled = 0;
    uint32_t bus_errors = 0, reboots = 0;
    uint32_t wait = 2500000;        // ACQ_WAIT as written
    gw_adc_fn adc = nullptr;
    void *adc_user = nullptr;
    bool clk_was = false, hs_was = false, vs_was = false, synced = false;
    uint32_t shown = 0, frames = 0;
    std::vector<uint16_t> picture, last;
};
Model *gw;

uint16_t garbage() {
    gw->noise ^= gw->noise << 13;
    gw->noise ^= gw->noise >> 17;
    gw->noise ^= gw->noise << 5;
    return static_cast<uint16_t>(gw->noise);
}

// The panel's side: a frame begins where both syncs rise, keep the pixels while DE is high
void panel(const Vfh_host &t) {
    bool rise = t.lcd_clk && !gw->clk_was;
    gw->clk_was = t.lcd_clk;
    if (!rise) return;
    if (!gw->hs_was && t.lcd_hsync && !gw->vs_was && t.lcd_vsync) {
        if (gw->synced && gw->shown == PIXELS) {
            std::swap(gw->picture, gw->last);
            gw->frames++;
        }
        gw->synced = true;
        gw->shown = 0;
    }
    if (gw->synced && t.lcd_de && gw->shown < PIXELS) gw->picture[gw->shown++] = t.lcd_rgb;
    gw->hs_was = t.lcd_hsync;
    gw->vs_was = t.lcd_vsync;
}

void tick() {
    Vfh_host &t = *gw->top;
    gw_adc s{};
    if (gw->adc) gw->adc(gw->adc_user, gw->clocks, &s);
    t.adc_a_rise = s.a_rise;
    t.adc_a_fall = s.a_fall;
    t.adc_b_rise = s.b_rise;
    t.adc_b_fall = s.b_fall;
    t.rst = gw->clocks < gw->reset_clocks;
    t.lock = gw->clocks >= gw->lock_at;
    t.clk = 1;
    t.eval();
    t.clk = 0;
    t.eval();
    gw->clocks++;
    gw->edge += CLOCK;
    if (gw->watch && t.bus_q != gw->sampled) {
        gw->bus_errors++;
        gw->watch = false;
    }
    if (t.reboot) gw->reboots++;
    if (t.restart) gw->reset_clocks = gw->clocks + 65536;
    panel(t);
}

void advance(int64_t ps) {
    int64_t until = gw->now + ps;
    while (gw->edge <= until) tick();
    gw->now = until;
}

void write(uint8_t index, uint16_t value) {
    Vfh_host &t = *gw->top;
    t.bus_a = index;
    t.bus_ne = 0;
    t.bus_d = garbage();
    advance(SETUP);
    t.bus_nwe = 0;
    t.bus_d = value;
    advance(STROBE);
    t.bus_nwe = 1;
    advance(HOLD);
    t.bus_ne = 1;
    t.bus_d = garbage();
    t.bus_a = static_cast<uint8_t>(garbage());
    advance(GAP);
}

}  // namespace

bool gw_open(const struct gw_config *cfg) {
    if (gw) return false;
    gw = new Model;
    gw->reset_clocks = cfg && cfg->reset_clocks ? cfg->reset_clocks : 2 + 65536;
    uint32_t seed = cfg && cfg->seed ? cfg->seed : 7;
    gw->noise = seed;
    gw->picture.assign(PIXELS, 0);
    gw->last.assign(PIXELS, 0);
    gw->ctx = std::make_unique<VerilatedContext>();
    gw->ctx->randReset(2);  // as run.py's +verilator+rand+reset+2: a missing reset can't pass by reading 0
    gw->ctx->randSeed(static_cast<int>(seed));
    gw->top = std::make_unique<Vfh_host>(gw->ctx.get());
    Vfh_host &t = *gw->top;
    t.bus_ne = t.bus_noe = t.bus_nwe = 1;
    t.rst = 1;
    t.lock = 1;
    t.clk = 0;
    t.eval();
    return true;
}

void gw_close(void) {
    if (!gw) return;
    gw->top->final();
    delete gw;
    gw = nullptr;
}

void gw_write(uint8_t index, uint16_t value) {
    if (MS == 125000 || (index & 0xFE) != ACQ_WAIT) return write(index, value);
    gw->wait = index & 1 ? (gw->wait & 0xFFFFU) | static_cast<uint32_t>(value) << 16 : (gw->wait & 0xFFFF0000U) | value;
    uint32_t w = static_cast<uint32_t>(static_cast<uint64_t>(gw->wait) * MS / 125000);
    write(ACQ_WAIT, static_cast<uint16_t>(w));
    write(ACQ_WAIT + 1, static_cast<uint16_t>(w >> 16));
}

uint16_t gw_read(uint8_t index) {
    Vfh_host &t = *gw->top;
    t.bus_a = index;
    t.bus_ne = 0;
    t.bus_noe = 0;  // mode 1: with NE
    advance(READ - SAMPLE);
    gw->sampled = t.bus_q;
    gw->watch = true;
    advance(SAMPLE);
    gw->watch = false;
    t.bus_ne = 1;
    t.bus_noe = 1;
    t.bus_a = static_cast<uint8_t>(garbage());
    advance(GAP);
    return gw->sampled;
}

uint32_t gw_bus_errors(void) { return gw->bus_errors; }

void gw_drop_lock(uint64_t n) {
    gw->lock_at = gw->clocks + n;
    gw->reset_clocks = gw->lock_at + 65536;
}

void gw_run_clocks(uint64_t n) {
    if (n) advance(gw->edge + static_cast<int64_t>(n - 1) * CLOCK - gw->now);
}

void gw_run_us(uint32_t us) { advance(static_cast<int64_t>(us) * 1000000); }

uint64_t gw_clocks(void) { return gw->clocks; }

uint64_t gw_time_ns(void) { return static_cast<uint64_t>(gw->now / 1000); }

uint32_t gw_ms_ns(void) { return MS * 8; }

uint32_t gw_millis(void) { return static_cast<uint32_t>(gw_time_ns() / gw_ms_ns()); }

void gw_adc_source(gw_adc_fn fn, void *user) {
    gw->adc = fn;
    gw->adc_user = user;
}

void gw_get_pins(struct gw_pins *p) {
    const Vfh_host &t = *gw->top;
    *p = gw_pins{};
    p->adc_clk_on = t.adc_clk_on;
    p->adc_clk_late = t.adc_clk_late;
    p->adc_route = t.adc_route;
    p->adc_steps = t.adc_steps;
    p->fe_att = t.fe_att;
    p->fe_gain = t.fe_gain;
    p->fe_dc = t.fe_dc;
    p->fe_bwl = t.fe_bwl;
    p->fe_pos = t.fe_pos;
    p->dac = t.dac;
    p->gen_off = t.gen_off;
    p->gen_range = t.gen_range;
    p->gen_offset = t.gen_offset;
    p->backlight = t.backlight;
    p->buzzer = t.buzzer;
    p->probe_comp = t.probe_comp;
    p->meter = t.meter;
    p->lcd_reset = t.lcd_reset;
    p->reboots = gw->reboots;
    p->reboot_addr = t.reboot_addr;
}

uint32_t gw_panel_frames(void) { return gw->frames; }

const uint16_t *gw_panel_frame(void) { return gw->frames ? gw->last.data() : nullptr; }
