#include "settings.h"

#include <stddef.h>
#include <string.h>

#include "beep.h"
#include "board.h"
#include "busy_wait.h"
#include "dataflash.h"
#include "decode_scpi.h"
#include "dflash_report.h"
#include "flash.h"
#include "gd32f303.h"
#include "gen.h"
#include "hot.h"
#include "genwave.h"
#include "hot.h"
#include "hw.h"
#include "ilv.h"
#include "layout.h"
#include "log.h"
#include "logs_app.h"
#include "mlog.h"
#include "meter_ui.h"
#include "trigout.h"
#include "uart_scpi.h"
#include "meter.h"
#include "meteralarm.h"
#include "meterloop.h"
#include "powermgr.h"
#include "refs_app.h"
#include "scheme.h"
#include "scope.h"
#include "scope_ui.h"
#include "scpi.h"
#include "settings_level.h"
#include "settings_log.h"
#include "settings_record.h"
#include "spi_hw.h"
#include "sysmenu.h"
#include "timebase.h"
#include "vdiv.h"

#define VERSION SETTINGS_VERSION  // settings_record.h: changed whenever struct settings changes
#define CHECK_MS 250U       // compare with the stored copy this often
#define QUIET_MS 1000U      // no command line over USB or USART0 for this long before a write
#define RETRY_MS 60000U     // after a failed write
#define BUSY_MAX_MS 3000U   // a ring save still waiting on an erase after this long has failed

static struct settings defaults, stored, seen;
static uint32_t changed_at, last_check, retry_at, lines_seen, lines_at;
static struct busy_wait busy;
static uint8_t acq_stored;          // the acquisition byte applied last: what this gateware can't take is kept from it
static uint8_t persist_stored;      // Persistence as applied last, kept where this gateware has none
static uint8_t interp_stored;       // Interpolation the same way
static uint8_t thin_stored;         // and Thin trace
static bool vernier_stored;         // Timebase > Fine, the same way

// The timebase a record holds: its fine one where that is valid and `timebase` its nearest step
static unsigned stored_timebase(const struct settings *s) {
    unsigned f = s->tb_fine[0] | (unsigned)s->tb_fine[1] << 8;
    return timebase_is_fine(f) && timebase_valid(f) && timebase_nearest(f) == s->timebase ? f : s->timebase;
}
static bool vdiv_stored[2];         // each Channel > Fine as well
static uint8_t avg_stored;          // averaging's byte the same way
static uint8_t segs_stored;         // and the segments' number
static enum scope_acq acq_applied;  // the mode applying it gave
static struct ilv_cal other_trims;  // the trims found under the gateware that isn't running: kept, never applied
static int16_t far2_stored;         // ext.level2, kept with trig_stored
static struct settings_serial ser_stored;  // the UART trigger's block, for an image without it
static struct settings_i2c i2c_stored;     // and I2C's
static struct settings_trig trig_stored;  // the trigger block applied last: stock's gateware stores it back unchanged

static const struct slog_flash *fl;  // the data flash's settings ring; NULL without the chip: nothing is kept
static const char *store_text = "none (data flash unusable, nothing is kept)";

static unsigned probe_idx(unsigned factor) { return factor >= 1000 ? 3 : factor >= 100 ? 2 : factor >= 10 ? 1 : 0; }

// The V/div a record holds: its fine one where that is valid and the step beside it its nearest
static uint32_t stored_vdiv(const struct settings *s, int ch) {
    unsigned r = ch == 2 ? s->ch2_range : s->ch1_range;
    uint32_t uv = vdiv_of_code(settings_vdiv(s, ch));
    return uv && vdiv_nearest(uv) == r ? uv : vdiv_step_uv(r);
}

// The levels are kept in counts of the nearest step, so an older build finds the same volts; with a fine V/div also in
// its range's, which are what the level is made of
static long step_tip_mv(const struct scope_channel *c) {
    return (long)(vdiv_step_uv(vdiv_nearest(c->uv)) / 1000U) * c->probe;
}
static long range_tip_mv(const struct scope_channel *c) { return (long)scope_range_mv(c->range) * c->probe; }
static int8_t range_counts(int64_t uv, const struct scope_channel *c) {
    return (int8_t)(settings_level_pack(uv, range_tip_mv(c)) - SL_ZERO);
}
static int64_t counts_uv(int8_t n, const struct scope_channel *c) {
    return settings_level_unpack((int16_t)(SL_ZERO + n), range_tip_mv(c));
}
static bool fine_vdiv(const struct scope_channel *c) { return c->uv != vdiv_step_uv(c->range); }

// Our gateware's trigger kinds as the record keeps them: a default as 0
static void collect_trig(struct settings_trig *b, const struct scope_trigger *t, const struct scope_channel *src) {
    memset(b, 0, sizeof *b);
    b->kind = scope_kind_bus(t->kind) ? SCOPE_TK_EDGE : (uint8_t)t->kind;  // UART, I2C: in their own blocks
    b->when = (uint8_t)t->when;
    b->nth = t->nth == SCOPE_TRIG_NTH_DEFAULT ? 0U : t->nth;
    b->low_ns = t->low_ns == SCOPE_TRIG_LOW_NS ? 0U : t->low_ns;
    b->up_ns = t->up_ns == SCOPE_TRIG_UP_NS ? 0U : t->up_ns;
    b->hold_ns = t->hold_ns;
    b->level2 = (int16_t)(settings_level_pack(t->level2_uv, step_tip_mv(src)) - SL_ZERO);
    if (fine_vdiv(src)) {
        b->range_level = range_counts(t->level_uv, src);
        b->range_level2 = range_counts(t->level2_uv, src);
    }
    settings_trig_set_more(b, (uint8_t)((t->nrej ? SETTINGS_T_NREJ : 0U) |
                                        (t->edge == SCOPE_EDGE_EITHER ? SETTINGS_T_EITHER : 0U) |
                                        (t->coupling == SCOPE_TC_LFREJ ? SETTINGS_T_LFREJ : 0U)));
    settings_trig_seal(b);
}

// Each only where it differs; the kind last, so its first capture has its limits and levels
static void apply_trig(const struct settings_trig *b, int16_t far2, const struct scope_channel *src) {
    struct scope_trigger t;
    scope_trigger(&t);
    uint32_t low = b->low_ns ? b->low_ns : SCOPE_TRIG_LOW_NS, up = b->up_ns ? b->up_ns : SCOPE_TRIG_UP_NS;
    unsigned nth = b->nth ? b->nth : SCOPE_TRIG_NTH_DEFAULT;
    int64_t uv2 = settings_level_unpack((int16_t)(SL_ZERO + b->level2), step_tip_mv(src));
    if (fine_vdiv(src)) uv2 = counts_uv(b->range_level2, src);
    uv2 = settings_far_level(far2, range_tip_mv(src), uv2);
    if (low != t.low_ns) scope_set_trig_time(false, low);
    if (up != t.up_ns) scope_set_trig_time(true, up);
    if (b->when != t.when) scope_set_trig_when((enum scope_when)b->when);
    if (nth != t.nth) scope_set_nth(nth);
    if (b->hold_ns != t.hold_ns) scope_set_holdoff(b->hold_ns);
    if (uv2 != t.level2_uv) scope_set_trigger2_uv(uv2);
    uint8_t more = settings_trig_more(b);
    scope_set_noise_reject(more & SETTINGS_T_NREJ);  // nothing written where it is the same
    if (b->kind != t.kind && !scope_kind_bus(t.kind)) scope_set_trig_kind((enum scope_trig_kind)b->kind);
    if ((more & SETTINGS_T_EITHER) && t.edge == SCOPE_EDGE_RISE) scope_set_edge(SCOPE_EDGE_EITHER);
    if ((more & SETTINGS_T_LFREJ) && t.coupling == SCOPE_TC_AC) scope_set_coupling(SCOPE_TC_LFREJ);  // AC's level
}

// A level's volts in counts of its channel's range, which are what it is made of
static int32_t count_uv(int ch) {
    struct scope_channel c;
    scope_channel(ch, &c);
    return (int32_t)(scope_range_mv(c.range) * 40U);
}

// As UART's block below; with I2C also the level of the channel that isn't the trigger's source
static void collect_i2c(struct settings_i2c *b, const struct scope_trigger *t) {
    struct scope_i2c v;
    int other = 3 - t->source;
    if (scope_can_i2c() || t->kind == SCOPE_TK_I2C) {
        scope_i2c(&v);
        settings_set_i2c(&i2c_stored, &v, decode_sda(), t->kind == SCOPE_TK_I2C, t->coupling != SCOPE_TC_DC,
                         scope_level_dc_uv(other) / count_uv(other));
    } else if (settings_i2c(&i2c_stored, &v) && t->kind != SCOPE_TK_EDGE) {
        settings_set_i2c(&i2c_stored, &v, i2c_stored.sda + 1, false, false, 0);
    }
    *b = i2c_stored;
}

static void collect(struct settings *s) {
    struct scope_info si;
    struct scope_channel c1, c2;
    struct scope_trigger t;
    scope_info(&si);
    scope_channel(1, &c1);
    scope_channel(2, &c2);
    scope_trigger(&t);
    memset(s, 0, sizeof *s);
    s->boot_mode = (uint8_t)modes_current();
    s->timebase = (uint8_t)timebase_nearest(si.timebase);
    if (timebase_is_fine(si.timebase)) s->tb_fine[0] = (uint8_t)si.timebase, s->tb_fine[1] = (uint8_t)(si.timebase >> 8);
    s->vernier = scope_can_fine() ? scope_vernier() : vernier_stored;
    s->ch1_range = (uint8_t)vdiv_nearest(c1.uv);
    s->ch2_range = (uint8_t)vdiv_nearest(c2.uv);
    settings_set_vdiv(s, 1, vdiv_code(scope_can_fine() ? scope_vdiv_vernier(1) : vdiv_stored[0], c1.uv));
    settings_set_vdiv(s, 2, vdiv_code(scope_can_fine() ? scope_vdiv_vernier(2) : vdiv_stored[1], c2.uv));
    s->ch2_on = c2.on;
    s->trig_source = t.source;
    s->trig_falling = t.edge == SCOPE_EDGE_FALL;  // Either: in the trigger's block
    s->trig_sweep = (uint8_t)t.sweep;
    // LF reject: in the trigger's block. With UART and I2C DC, as their level: an image or a build without them takes it as Edge
    s->trig_ac = t.coupling != SCOPE_TC_DC && !scope_kind_bus(t.kind);
    struct scope_channel src;  // the source's V/div at the tip (the probe is kept apart, `probe[]`)
    scope_channel(t.source, &src);
    s->trig_mv = settings_level_pack(t.level_uv, step_tip_mv(&src));
    settings_set_pos(s, 1, c1.pos);
    settings_set_pos(s, 2, c2.pos);
    s->ext.level = settings_level_far(t.level_uv, range_tip_mv(&src));
    s->ext.level2 = scope_can_trig_kinds() ? settings_level_far(t.level2_uv, range_tip_mv(&src)) : far2_stored;
    s->hoff = scope_hoff_setting();
    s->tref = (uint8_t)(scope_tref() == SCOPE_TREF_CENTER ? 0 : 1 + scope_tref());  // 0: the default
    bool readouts;
    uint16_t meas;
    scope_ui_prefs(&meas, &s->meas_ch, &readouts);
    s->meas_on = meas & ((1U << SETTINGS_MEAS_CORE) - 1U);
    s->meas_more = (uint8_t)(meas >> SETTINGS_MEAS_CORE);
    s->readouts = readouts;
    s->meas_both = scope_ui_meas_both();
    settings_set_refs(s, refs_app_state());
    settings_set_more(s, (uint8_t)((scope_ui_single_save() ? SETTINGS_M_SINGLE_SAVE : 0U) |
                                   (scheme_contrast() ? SETTINGS_M_CONTRAST : 0U) |
                                   (scope_ui_dec_table() ? SETTINGS_M_DEC_TABLE : 0U) | (gen_load_ohm() ? SETTINGS_M_GEN_LOAD : 0U) |
                                   (uint8_t)(logs_app_interval() << SETTINGS_M_LOGINT_SHIFT & SETTINGS_M_LOGINT)));
    s->brightness = (uint8_t)powermgr_brightness();
    settings_set_dim(s, (unsigned)powermgr_dim());
    s->autooff = (uint8_t)powermgr_autooff();
    s->meter_func = (uint8_t)meter_saved_func();
    enum gen_shape shape = gen_shape_now();  // older builds take sine for Arb, the ramp for the triangle, the pulse for the timed one
    s->gen_shape = (uint8_t)(shape == GEN_ARB ? GEN_SINE : shape == GEN_TRI ? GEN_RAMP : shape == GEN_TIMED ? GEN_PULSE : shape);
    settings_set_timed(&s->timed, gen_time(true), gen_time(false), shape == GEN_TIMED);
    s->gen_tri = shape == GEN_TRI;
    settings_set_arb(s, (uint8_t)((shape == GEN_ARB ? SETTINGS_ARB_ON : 0U) | (unsigned)gen_arb()));
    s->gen_duty = (uint8_t)gen_duty();
    s->gen_symmetry = (uint8_t)gen_symmetry();
    s->gen_freq_hz = gen_freq();
    s->gen_amp_mv = (int32_t)gen_amplitude_mv();
    s->gen_offset_mv = (int32_t)gen_offset_mv();
    settings_set_dec_proto(s, (uint8_t)decode_proto(), decode_rx());
    s->dec_source = (uint8_t)decode_source();
    s->dec_baud = decode_baud();
    s->dec_ascii = decode_radix() == DECODE_ASCII;
    s->spare_e = decode_radix() == DECODE_DEC;  // Show as: Dec, which dec_ascii can't say
    bool own = scope_own_trims();  // each gateware's trims in their own place, the other's as they were stored
    s->ilv = own ? other_trims : *scope_ilv();
    settings_set_own_trims(s, own ? scope_ilv() : &other_trims);
    s->trend_span = meter_ui_trend_span();
    s->hv_off = !meter_ui_hv_on();
    s->hv_dc = (uint8_t)(meter_ui_hv_volts(false) == METER_HV_DC ? 0U : meter_ui_hv_volts(false));  // 0: the default
    s->hv_ac = (uint8_t)(meter_ui_hv_volts(true) == METER_HV_AC ? 0U : meter_ui_hv_volts(true));
    s->hv_colour = (uint8_t)meter_ui_hv_colour();
    s->meter_dbm = (uint8_t)meter_ui_dbm_ref();
    s->meter_diode = meter_diode_beep();
    const struct meterloop *lp = meter_ui_loop_settings();
    s->loop_low = lp->low;
    s->loop_high = lp->high - SETTINGS_LOOP_HIGH;
    s->loop_unit = lp->unit;
    s->loop_flags = lp->flags;
    settings_set_clamp_factor(s, meter_ui_clamp_factor());
    settings_set_alarm(s, meter_ui_alarm_settings());
    settings_ext_seal(&s->ext);
    s->probe[0] = (uint8_t)(1 + probe_idx(c1.probe));
    s->probe[1] = (uint8_t)(1 + probe_idx(c2.probe));
    s->input[0] = c1.input;
    s->input[1] = c2.input;
    s->flags = (uint8_t)((c1.bwl ? SETTINGS_F_BWL1 : 0U) | (c2.bwl ? SETTINGS_F_BWL2 : 0U) |
                         (scope_ui_grid() ? 0U : SETTINGS_F_NO_GRID) | (beep_enabled() ? SETTINGS_F_BEEP : 0U) |
                         (unsigned)scope_roll_mode() << SETTINGS_F_ROLL_SHIFT | (scope_peak() ? SETTINGS_F_PEAK : 0U));
    s->disp = (uint8_t)((scope_ui_span_record() ? SETTINGS_D_SPAN_RECORD : 0U) | ((unsigned)powermgr_wake() & SETTINGS_D_WAKE_MASK));
    uint8_t acq = scope_acq() == SCOPE_ACQ_HRES ? SETTINGS_A_HRES : 0U;
    if (scope_acq() != acq_applied) {  // a mode picked: Hi-res or Average given up for good
        acq_stored &= (uint8_t)~SETTINGS_A_HRES;
        avg_stored &= (uint8_t)~SETTINGS_V_ON;
    }
    bool hres_kept = (acq_stored & SETTINGS_A_HRES) && !scope_can_hires();
    settings_set_acq(s, settings_acq_keep(acq, acq_stored, hres_kept));
    s->segs = !scope_can_segments() ? segs_stored
              : scope_segments() == SCOPE_SEGS_DEFAULT ? 0U : (uint8_t)(scope_segments() + 1U);
    s->avg = avg_stored;
    if (scope_can_average())
        s->avg = (uint8_t)((scope_averages() == SCOPE_AVG_LOG2 ? 0U : scope_averages()) |
                           (scope_acq() == SCOPE_ACQ_AVG ? SETTINGS_V_ON : 0U));
    s->persist = scope_can_persist() ? scope_persist() : persist_stored;
    s->interp = scope_can_sinc() ? !scope_sinc() : interp_stored;
    s->timed.thin = scope_can_thin() ? scope_thin() : thin_stored;
    // Stock's gateware can't take the kinds: its block stays as stored, so a fall back to stock loses none
    // (provisional, 2026-12-19: chosen for the owner, to confirm)
    if (scope_can_trig_kinds()) collect_trig(&s->trig, &t, &src);
    else s->trig = trig_stored;
    s->ser = ser_stored;
    struct scope_serial ser;
    if (scope_can_serial() || t.kind == SCOPE_TK_SERIAL) {  // the second: our gateware lost meanwhile (gwfault.c)
        scope_serial(&ser);
        settings_set_serial(&s->ser, &ser, t.kind == SCOPE_TK_SERIAL, t.coupling != SCOPE_TC_DC);
        ser_stored = s->ser;  // so a gateware lost later doesn't bring the last boot's back
    } else if (settings_serial(&s->ser, &ser) && t.kind != SCOPE_TK_EDGE) {
        settings_set_serial(&s->ser, &ser, false, false);  // another kind picked meanwhile: UART given up
    }
    collect_i2c(&s->i2c, &t);
}

// UART's settings, and it as the kind or not any more: before the level, which with it is DC's whatever the coupling
static void apply_serial(const struct settings_serial *b) {
    struct scope_trigger t;
    struct scope_serial s, now;
    bool on = settings_serial(b, &s);
    ser_stored = *b;
    if (!scope_can_serial()) return;
    scope_serial(&now);
    if (memcmp(&s, &now, sizeof s)) scope_set_serial(&s);
    scope_trigger(&t);
    if (on != (t.kind == SCOPE_TK_SERIAL)) scope_set_trig_kind(on ? SCOPE_TK_SERIAL : SCOPE_TK_EDGE);
}

static void apply_i2c(const struct settings_i2c *b, int source) {
    struct scope_trigger t;
    struct scope_i2c v;
    bool on = settings_i2c(b, &v);
    i2c_stored = *b;
    decode_set_sda(b->sda == 1U ? 2 : 1);  // the decoder's own source, applied later, wins
    if (!scope_can_i2c()) return;
    scope_set_i2c(&v);  // nothing is written where it is the same, here and in the next
    scope_set_i2c_sda(decode_sda());
    if (on) scope_level_dc_restore(3 - source, b->other * count_uv(3 - source));
    scope_trigger(&t);
    if (on != (t.kind == SCOPE_TK_I2C)) scope_set_trig_kind(on ? SCOPE_TK_I2C : SCOPE_TK_EDGE);
}

static void text_i2c(struct tw *w, const struct scope_i2c *v, unsigned sda) {
    static const char *const events[] = {"start", "stop", "restart", "address", "data", "no_ack"};
    static const char *const dirs[] = {"either", "read", "write"}, *const acks[] = {"any", "ack", "no_ack"};
    static const char *const quals[] = {"equal", "not_equal", "greater", "less"};
    tw_kvu(w, "trigger_i2c_sda_channel", 1U + sda);
    tw_kv(w, "trigger_i2c_event", events[v->event]);
    tw_kvu(w, "trigger_i2c_address", v->addr);
    tw_kvu(w, "trigger_i2c_address_mask", v->addr_mask);
    tw_kv(w, "trigger_i2c_direction", dirs[v->dir]);
    tw_kv(w, "trigger_i2c_compare", quals[v->qual]);
    tw_kvu(w, "trigger_i2c_value", v->value);
    tw_kvu(w, "trigger_i2c_value_mask", v->mask);
    tw_kvu(w, "trigger_i2c_value2", v->value2);
    tw_kvu(w, "trigger_i2c_value2_mask", v->mask2);
    tw_kvu(w, "trigger_i2c_byte", v->nth);  // 0: any
    tw_kv(w, "trigger_i2c_acknowledge", acks[v->ack]);
}

SLOW static void time_kv(struct tw *w, const char *key, struct gentime t) {  // "generator_high=0.250s"
    static const char *const units[GENTIME_UNITS] = {"us\n", "ms\n", "s\n"};
    tw_str(w, key);
    tw_u(w, t.milli / 1000U);
    tw_chr(w, '.');
    for (uint32_t d = 100; d; d /= 10) tw_chr(w, (char)('0' + t.milli / d % 10));
    tw_str(w, units[t.unit]);
}

// Each setting through the setter its menu, key or SCPI command uses, only where it differs (an unchanged
// boot writes nothing new to the FPGA): CH2 before its range and the trigger source, the source before its level.
void settings_text(struct tw *w) {
    static const char *const shapes[] = {"sine", "square", "ramp", "pulse"}, *const sweeps[] = {"auto", "normal", "single"};
    static const char *const protos[] = {"off", "uart", "i2c", "spi", "rs232", "rs485", "lin", "can", "modbus", "onewire", "mdio", "ir", "ws2812"};
    static const uint16_t factors[] = {1, 10, 100, 1000};
    struct settings s;
    struct scope_trigger t;
    collect(&s);
    scope_trigger(&t);
    tw_kv(w, "screen", modes_name((enum app_mode)s.boot_mode));
    tw_kv(w, "timebase", scope_timebase_name_of(stored_timebase(&s)));
    tw_kv(w, "timebase_fine", s.vernier == 1 ? "on" : "off");
    tw_kvi(w, "horizontal_offset_columns", s.hoff);
    tw_kvu(w, "trigger_point_percent", s.tref ? 10U + 40U * (s.tref - 1U) : 50U);
    for (unsigned c = 0; c < 2; c++) {
        char k[24] = "ch1_";
        k[2] = (char)('1' + c);
        static const char *const inputs[] = {"dc", "ac", "gnd"};
        const char *name[] = {"vdiv", "probe", "on", "coupling", "bw_limit", "vdiv_fine", "position_counts"};
        for (unsigned i = 0; i < 7; i++) {
            unsigned n = 4;
            for (const char *p = name[i]; *p; p++) k[n++] = *p;
            k[n] = 0;
            if (i == 0) tw_kv(w, k, vdiv_name(stored_vdiv(&s, (int)c + 1)));
            else if (i == 1) tw_kvu(w, k, s.probe[c] >= 1 && s.probe[c] <= 4 ? factors[s.probe[c] - 1] : 0);
            else if (i == 2) tw_kv(w, k, c == 0 || s.ch2_on ? "yes" : "no");
            else if (i == 3) tw_kv(w, k, inputs[s.input[c] <= 2 ? s.input[c] : 0]);
            else if (i == 6) tw_kvi(w, k, settings_pos(&s, (int)c + 1));
            else if (i == 5) tw_kv(w, k, settings_vdiv(&s, (int)c + 1) ? "on" : "off");
            else tw_kv(w, k, s.flags & (c ? SETTINGS_F_BWL2 : SETTINGS_F_BWL1) ? "yes" : "no");
        }
    }
    tw_kvu(w, "trigger_source", s.trig_source);
    tw_kv(w, "trigger_edge", t.edge == SCOPE_EDGE_EITHER ? "either" : s.trig_falling ? "falling" : "rising");
    tw_kv(w, "trigger_sweep", sweeps[s.trig_sweep > 2 ? 0 : s.trig_sweep]);
    tw_kv(w, "trigger_coupling", t.coupling == SCOPE_TC_LFREJ ? "lf_reject" : t.coupling == SCOPE_TC_AC ? "ac" : "dc");
    static const char *const kinds[] = {"edge", "pulse", "runt", "window", "slope", "timeout", "nth_edge"};
    static const char *const events[] = {"start", "stop", "data", "parity_error", "framing_error"};
    static const char *const quals[] = {"equal", "not_equal", "greater", "less"};
    static const char *const whens[] = {"greater", "less", "inside", "outside", "any"};
    struct settings_trig tb = s.trig;  // collect sealed it: in range
    struct scope_serial ser;
    struct scope_i2c i2c;
    bool uart = settings_serial(&s.ser, &ser);
    tw_kv(w, "trigger_type", settings_i2c(&s.i2c, &i2c) ? "i2c" : uart ? "uart" : kinds[tb.kind < SCOPE_TK_SERIAL ? tb.kind : 0]);
    tw_kv(w, "trigger_when", whens[tb.when < SCOPE_WHENS ? tb.when : 0]);
    tw_kvu(w, "trigger_lower_ns", tb.low_ns ? tb.low_ns : SCOPE_TRIG_LOW_NS);
    tw_kvu(w, "trigger_upper_ns", tb.up_ns ? tb.up_ns : SCOPE_TRIG_UP_NS);
    tw_kvu(w, "trigger_holdoff_ns", tb.hold_ns);
    tw_kvu(w, "trigger_nth_edge", tb.nth ? tb.nth : SCOPE_TRIG_NTH_DEFAULT);
    tw_kvi(w, "trigger_level2_counts", tb.level2);
    tw_kv(w, "trigger_noise_reject", settings_trig_more(&tb) & SETTINGS_T_NREJ ? "on" : "off");
    tw_kv(w, "trigger_uart_event", events[ser.event]);
    tw_kv(w, "trigger_uart_compare", quals[ser.qual]);
    tw_kvu(w, "trigger_uart_value", ser.value);
    tw_kv(w, "trigger_uart_base", ser.ascii ? "ascii" : "hex");
    tw_kvu(w, "trigger_uart_burst", ser.burst);
    tw_kvu(w, "trigger_uart_idle_us", ser.idle_us);
    text_i2c(w, &i2c, s.i2c.sda);
    tw_kv(w, "single_save", settings_more(&s) & SETTINGS_M_SINGLE_SAVE ? "on" : "off");
    tw_kv(w, "decode_view", settings_more(&s) & SETTINGS_M_DEC_TABLE ? "table" : "strip");
    tw_kv(w, "meter_log_interval", mlog_interval_name((settings_more(&s) & SETTINGS_M_LOGINT) >> SETTINGS_M_LOGINT_SHIFT));
    tw_kvi(w, "trigger_level_mv", t.level_mv);
    tw_kvu(w, "measure_panel_bits", s.meas_on | (unsigned)s.meas_more << SETTINGS_MEAS_CORE);
    tw_kvu(w, "measure_channel", s.meas_ch);
    tw_kvu(w, "measure_both", s.meas_both);
    tw_kvu(w, "references", settings_refs(&s));
    tw_kvu(w, "readouts", s.readouts);
    uint8_t arb = settings_arb(&s);
    struct gentime high, low;
    bool timed = settings_timed(&s.timed, &high, &low) && s.gen_shape == GEN_PULSE;
    tw_kv(w, "generator_shape", arb & SETTINGS_ARB_ON ? "library" : s.gen_tri ? "triangle" : timed ? "timed" : shapes[s.gen_shape > 3 ? 0 : s.gen_shape]);
    tw_kv(w, "generator_library_shape", genwave_names[arb & SETTINGS_ARB_WAVE]);
    tw_kvu(w, "generator_hz", (uint32_t)s.gen_freq_hz);
    tw_kvi(w, "generator_amplitude_mv", s.gen_amp_mv);
    tw_kvi(w, "generator_offset_mv", s.gen_offset_mv);
    tw_kv(w, "generator_load", settings_more(&s) & SETTINGS_M_GEN_LOAD ? "50_ohm" : "high_z");
    tw_kvu(w, "generator_duty_pct", s.gen_duty);
    time_kv(w, "generator_high=", high);
    time_kv(w, "generator_low=", low);
    tw_kvu(w, "generator_symmetry_pct", s.gen_symmetry);
    tw_kvu(w, "meter_function", s.meter_func);
    tw_kvu(w, "meter_trend_span", s.trend_span);
    tw_kvu(w, "meter_warning", !s.hv_off);
    tw_kvu(w, "meter_warning_dc_v", s.hv_dc ? s.hv_dc : METER_HV_DC);
    tw_kvu(w, "meter_warning_ac_v", s.hv_ac ? s.hv_ac : METER_HV_AC);
    tw_kvu(w, "meter_warning_colour", s.hv_colour);
    tw_kvu(w, "meter_dbm_ohms", meterfmt_dbm_ohms(s.meter_dbm));  // 0: off
    tw_kv(w, "meter_diode_beep", s.meter_diode == 1 ? "on" : "off");
    tw_kvi(w, "meter_loop_low_tenths", s.loop_low);
    tw_kvi(w, "meter_loop_high_tenths", s.loop_high + SETTINGS_LOOP_HIGH);
    tw_kvu(w, "meter_loop_unit", s.loop_unit);
    tw_kvu(w, "meter_loop_flags", s.loop_flags);
    tw_kvi(w, "meter_clamp_uv_per_a", settings_clamp_factor(&s) * 10);
    struct meteralarm al;
    settings_alarm(&s, &al);
    tw_kv(w, "meter_alarm", (const char *const[]){"off", "above", "below", "outside"}[al.mode]);
    tw_kv(w, "meter_alarm_unit", meteralarm_scpi_units[al.unit]);
    tw_kvi(w, "meter_alarm_high_thousandths", al.high);
    tw_kvi(w, "meter_alarm_low_thousandths", al.low);
    tw_kv(w, "decode_protocol", protos[settings_dec_proto(&s)]);  // core and dec_ext checked: below DECODE_PROTOS
    tw_kvu(w, "decode_source", s.dec_source);
    tw_kv(w, "decode_input", settings_dec_rx(&s) ? "receiver" : "difference");
    tw_kvu(w, "decode_baud", s.dec_baud);
    tw_kv(w, "decode_show_as", s.dec_ascii == 1 ? "ascii" : s.spare_e == 1 ? "dec" : "hex");
    tw_kvu(w, "brightness", s.brightness);
    tw_kvu(w, "dim_choice", settings_dim(&s));
    tw_kvu(w, "auto_off_choice", s.autooff);
    tw_kv(w, "wake_on", (const char *const[]){"keys", "meter", "scope", "both"}[s.disp & SETTINGS_D_WAKE_MASK]);
    static const char *const rolls[] = {"auto", "roll", "normal", "?"};
    tw_kv(w, "timebase_mode", rolls[(s.flags & SETTINGS_F_ROLL_MASK) >> SETTINGS_F_ROLL_SHIFT]);
    const char *acq = s.flags & SETTINGS_F_PEAK ? "peak" : "sample";
    if (settings_avg(&s) & SETTINGS_V_ON) acq = "average";
    tw_kv(w, "acquire_mode", settings_acq(&s) & SETTINGS_A_HRES ? "high_resolution" : acq);
    unsigned log2n = settings_avg(&s) & SETTINGS_V_LOG2;
    tw_kvu(w, "averages", 1U << (log2n ? log2n : SCOPE_AVG_LOG2));
    tw_kvu(w, "segments", scope_segments_value(settings_segs(&s)));
    tw_kv(w, "persistence", s.persist == 1 ? "infinite" : "off");
    tw_kv(w, "interpolation", s.interp == 1 ? "linear" : "sinc");
    tw_kv(w, "thin_trace", s.timed.thin == 1 ? "on" : "off");
    tw_kv(w, "measure_span", s.disp & SETTINGS_D_SPAN_RECORD ? "record" : "screen");
    tw_kv(w, "grid", s.flags & SETTINGS_F_NO_GRID ? "off" : "on");
    tw_kv(w, "key_beep", s.flags & SETTINGS_F_BEEP ? "on" : "off");
    tw_kv(w, "colours", settings_more(&s) & SETTINGS_M_CONTRAST ? "high_contrast" : "standard");
}

// Each setting through the setter its menu, key or SCPI command uses, only where it differs (an unchanged
// boot writes nothing new to the FPGA): CH2 before its range and the trigger source, the source before its level.
static void apply(const struct settings *s) {
    struct scope_info si;
    struct scope_channel c;
    struct scope_trigger t;
    for (int ch = 1; ch <= 2; ch++) {  // first: the trigger level below is read at the probe's tip
        static const uint16_t factor[4] = {1, 10, 100, 1000};
        unsigned code = s->probe[ch - 1];
        unsigned f = code >= 1 && code <= 4 ? factor[code - 1] : SCOPE_PROBE_DEFAULT;
        scope_channel(ch, &c);
        if (f != c.probe) scope_set_probe(ch, (int)f);
    }
    for (int ch = 1; ch <= 2; ch++) {
        bool bwl = s->flags & (ch == 1 ? SETTINGS_F_BWL1 : SETTINGS_F_BWL2);
        scope_channel(ch, &c);
        if (s->input[ch - 1] != c.input) scope_set_input(ch, (enum scope_input)s->input[ch - 1]);
        if (bwl != c.bwl) scope_set_bwl(ch, bwl);
    }
    scope_channel(2, &c);
    if (s->ch2_on != c.on) scope_set_display(2, s->ch2_on);
    for (int ch = 1; ch <= 2; ch++) {
        bool fine = vdiv_stored[ch - 1] = settings_vdiv(s, ch) != 0;
        if (scope_vdiv_vernier(ch) != fine) scope_set_vdiv_vernier(ch, fine);  // refused under stock's
        uint32_t uv = scope_can_fine() ? stored_vdiv(s, ch) : vdiv_step_uv(ch == 2 ? s->ch2_range : s->ch1_range);
        scope_channel(ch, &c);
        if (uv != c.uv) scope_set_vdiv_uv(ch, uv);
        if (settings_pos(s, ch) != c.pos) scope_pos_restore(ch, settings_pos(s, ch));  // before the levels: it is their limit
    }
    enum scope_roll roll = (enum scope_roll)((s->flags & SETTINGS_F_ROLL_MASK) >> SETTINGS_F_ROLL_SHIFT);
    if (roll != scope_roll_mode()) scope_set_roll(roll);  // before the timebase and position: it decides the window
    uint8_t acq = settings_acq(s);  // high resolution only under our gateware
    enum scope_acq mode = s->flags & SETTINGS_F_PEAK ? SCOPE_ACQ_PEAK : SCOPE_ACQ_SAMPLE;
    if ((acq & SETTINGS_A_HRES) && scope_can_hires()) mode = SCOPE_ACQ_HRES;
    segs_stored = s->segs;
    if (scope_can_segments()) {
        scope_set_segments(false);  // Restore defaults too
        scope_set_segments_n(settings_segs(s));
    }
    avg_stored = settings_avg(s);
    unsigned log2n = avg_stored & SETTINGS_V_LOG2;
    scope_set_averages(log2n ? log2n : SCOPE_AVG_LOG2);  // refused under stock's
    if ((avg_stored & SETTINGS_V_ON) && scope_can_average()) mode = SCOPE_ACQ_AVG;
    if (mode != scope_acq()) scope_set_acq(mode);
    scope_set_depth(scope_depth_max());  // an ACQ:MDEP lasts until power-off or Restore defaults
    acq_stored = acq;  // Hi-res under stock's gateware and an older build's length are kept, not applied
    acq_applied = scope_acq();
    persist_stored = s->persist == 1;
    if (scope_persist() != persist_stored) scope_set_persist(persist_stored != 0);  // refused under stock's
    interp_stored = s->interp == 1;
    if (scope_sinc() == interp_stored) scope_set_sinc(!interp_stored);  // the same
    thin_stored = s->timed.thin == 1;
    if (scope_thin() != thin_stored) scope_set_thin(thin_stored != 0);
    scope_info(&si);
    vernier_stored = s->vernier == 1;
    if (scope_vernier() != vernier_stored) scope_set_vernier(vernier_stored);  // refused under stock's; before the timebase
    unsigned tb = s->timebase < scope_timebase_count() ? stored_timebase(s) : scope_timebase_count() - 1U;  // 20-1000 s: 10 s
    if (timebase_is_fine(tb) && !scope_can_fine()) tb = s->timebase;
    int32_t hoff = tb == stored_timebase(s) ? s->hoff : 0;
    enum scope_tref tref = s->tref ? (enum scope_tref)(s->tref - 1) : SCOPE_TREF_CENTER;
    if (tref != scope_tref()) scope_set_tref(tref);  // before the position, which counts its time from there
    if (tb != si.timebase) scope_set_timebase(tb);
    if (hoff != scope_hoff_setting()) scope_hoff_restore(hoff);  // after the timebase: columns at that one
    scope_trigger(&t);
    if (t.gen || s->trig_source != t.source) scope_set_source(s->trig_source);
    scope_trigger(&t);
    if (s->trig_falling != t.edge) scope_set_edge(s->trig_falling ? SCOPE_EDGE_FALL : SCOPE_EDGE_RISE);
    bool ac = s->trig_ac || (s->ser.on == 1U && s->ser.ac == 1U && scope_can_serial()) ||
              (s->i2c.on == 1U && s->i2c.ac == 1U && scope_can_i2c());
    if (ac != t.coupling) scope_set_coupling(ac ? SCOPE_TC_AC : SCOPE_TC_DC);  // before the level: one is kept per coupling
    apply_serial(&s->ser);
    scope_trigger(&t);
    apply_i2c(&s->i2c, t.source);
    scope_trigger(&t);
    scope_channel(t.source, &c);
    bool trig_ok = settings_trig_valid(&s->trig);  // under stock's gateware kept, not applied
    int64_t uv = settings_level_unpack(s->trig_mv, step_tip_mv(&c));
    if (trig_ok && fine_vdiv(&c)) uv = counts_uv(s->trig.range_level, &c);
    bool same = c.uv == stored_vdiv(s, t.source);  // else a fine V/div under stock's: its counts are of another range
    if (same) uv = settings_far_level(s->ext.level, range_tip_mv(&c), uv);
    if (uv != t.level_uv) scope_set_trigger_uv(uv);
    if (trig_ok && scope_can_trig_kinds()) apply_trig(&s->trig, s->ext.level2, &c);
    far2_stored = trig_ok ? s->ext.level2 : 0;
    if (trig_ok) trig_stored = s->trig;
    else memset(&trig_stored, 0, sizeof trig_stored);
    if (s->trig_sweep != t.sweep) scope_set_sweep((enum scope_sweep)s->trig_sweep);
    scope_ui_set_prefs((uint16_t)(s->meas_on | s->meas_more << SETTINGS_MEAS_CORE), s->meas_ch, s->readouts);
    scope_ui_set_meas_both(s->meas_both != 0);
    refs_app_restore(settings_refs(s));

    powermgr_set_brightness(s->brightness);
    powermgr_set_dim((int)settings_dim(s));
    powermgr_set_autooff(s->autooff);
    powermgr_set_wake(s->disp & SETTINGS_D_WAKE_MASK);
    scope_ui_set_span_record(s->disp & SETTINGS_D_SPAN_RECORD);
    bool grid = !(s->flags & SETTINGS_F_NO_GRID);
    if (grid != scope_ui_grid()) scope_ui_set_grid(grid);
    beep_set(s->flags & SETTINGS_F_BEEP);
    scope_ui_set_single_save(settings_more(s) & SETTINGS_M_SINGLE_SAVE);
    scope_ui_set_dec_table(settings_more(s) & SETTINGS_M_DEC_TABLE);
    logs_app_set_interval((settings_more(s) & SETTINGS_M_LOGINT) >> SETTINGS_M_LOGINT_SHIFT);
    bool contrast = settings_more(s) & SETTINGS_M_CONTRAST;
    if (contrast != scheme_contrast()) sysmenu_set_scheme(contrast);  // an unchanged boot writes nothing new

    // The meter comes back in its last function, but never in a current one: that puts a shunt across the
    // leads, so DC V instead (AGENTS.md "never select a current path unasked"; owner).
    enum meter_func f = (enum meter_func)s->meter_func;
    if (meter_is_current(f) || f >= METER_FUNC_COUNT) f = METER_DCV;  // or the removed thermocouple
    meter_set_resume(f);  // taken up when the meter screen is entered (defaults come only from the scope screen)

    // The generator's settings only; its output stays as it is (off at boot)
    gen_set_freq(s->gen_freq_hz);
    gen_set_load(settings_more(s) & SETTINGS_M_GEN_LOAD ? 50 : 0);  // first: the limits of the two below
    gen_set_amplitude(s->gen_amp_mv);  // refused with a fallback record (1 Vpp only)
    gen_set_offset(s->gen_offset_mv);
    gen_set_duty(s->gen_duty);
    gen_set_symmetry(s->gen_symmetry);
    gen_set_arb((int)(settings_arb(s) & SETTINGS_ARB_WAVE));
    struct gentime high, low;
    bool timed = settings_timed(&s->timed, &high, &low);
    gen_set_time(true, high);
    gen_set_time(false, low);
    gen_select_shape(settings_arb(s) & SETTINGS_ARB_ON            ? GEN_ARB
                     : s->gen_tri && s->gen_shape == GEN_RAMP ? GEN_TRI
                     : timed && s->gen_shape == GEN_PULSE     ? GEN_TIMED
                                                              : (enum gen_shape)s->gen_shape);

    decode_set_proto((enum decode_proto)settings_dec_proto(s));
    decode_set_rx(settings_dec_rx(s));
    decode_set_source(s->dec_source);
    decode_set_baud(s->dec_baud);
    decode_set_radix(s->spare_e == 1 ? DECODE_DEC : s->dec_ascii == 1 ? DECODE_ASCII : DECODE_HEX);
    struct ilv_cal ours;
    settings_own_trims(s, &ours);
    const struct ilv_cal *now = scope_own_trims() ? &ours : &s->ilv;
    other_trims = scope_own_trims() ? s->ilv : ours;
    if (memcmp(now, scope_ilv(), sizeof *now)) scope_set_ilv(now);
    meter_ui_set_trend_span(s->trend_span);
    meter_ui_set_hv_on(!s->hv_off);
    meter_ui_set_hv_volts(false, s->hv_dc ? s->hv_dc : METER_HV_DC);
    meter_ui_set_hv_volts(true, s->hv_ac ? s->hv_ac : METER_HV_AC);
    meter_ui_set_hv_colour(s->hv_colour);
    if (!meter_ui_set_dbm_ref(s->meter_dbm)) meter_ui_set_dbm_ref(0);
    meter_set_diode_beep(s->meter_diode == 1);
    meter_ui_set_loop_settings(&(struct meterloop){s->loop_low, s->loop_high + SETTINGS_LOOP_HIGH, s->loop_unit, s->loop_flags});
    meter_ui_set_clamp(false);  // volts at power-on: amperes only when asked for
    meter_ui_set_clamp_factor(settings_clamp_factor(s));
    struct meteralarm al;
    settings_alarm(s, &al);
    meter_ui_set_alarm_settings(&al);
}

// True when the save is over (written or failed); false when it waits on a running erase (ring only, never with WAIT)
static bool save(const struct settings *s, uint32_t now, bool wait) {
    if (!fl) {  // no data flash: the settings are not kept; count it as saved so nothing is retried
        stored = *s;
        return true;
    }
    uint32_t c0 = DWT->CYCCNT;  // counts on through a waited write, unlike the SysTick
    enum slog_result r;
    if (!wait) r = slog_try_write(fl, VERSION, s, sizeof *s);
    else r = slog_write(fl, VERSION, s, sizeof *s) ? SLOG_OK : SLOG_FAILED;
    if (r == SLOG_BUSY) {
        if (busy_wait_ok(&busy, now, BUSY_MAX_MS)) return false;
        r = SLOG_FAILED;
    }
    busy_wait_end(&busy);
    uint32_t us = (DWT->CYCCNT - c0) / (rcu_ck_sys() / 1000000U);
    log_printf("settings: %s data flash, %lu us", r == SLOG_OK ? "saved to" : "save FAILED to", (unsigned long)us);
    if (r == SLOG_OK) stored = *s;
    else retry_at = now + RETRY_MS;
    return true;
}

// The data flash and which log the settings come from (a frame of its own: the boot stack stays short)
static __attribute__((noinline)) void open_store(void) {
    spi_hw_init();
    df_init(&spi_hw_bus);
    enum df_state dfs = df_open();
    const struct df_info *di = df_info();
    log_printf("data flash: %s, jedec %02X%02X%02X, status %02X %02X, sck %lu Hz", df_state_name(dfs), di->jedec[0],
               di->jedec[1], di->jedec[2], di->sr1, di->sr2, (unsigned long)spi_hw_hz());
    if (dfs == DF_READY) {
        uint16_t ver, len;
        uint32_t crc;
        fl = df_ring();
        store_text = slog_newest_sum(fl, &ver, &len, &crc) ? "data flash ring" : "data flash ring (empty)";
    }
    log_printf("settings: from the %s", store_text);
}

static __attribute__((noinline)) enum app_mode load_settings(enum app_mode boot) {
    collect(&defaults);  // the modules' boot state
    defaults.boot_mode = (uint8_t)boot;
    defaults.meter_func = METER_DCV;
    defaults.timed.thin = 1;  // since 0.26.0 (owner); a record without it was made while Off was the default, and stays Off
    struct settings s;
    uint8_t raw[sizeof s];  // a newer build's longer record is cut here: slog_merge reads no further
    uint16_t len = 0;
    int taken = fl && slog_read_any(fl, VERSION, raw, sizeof raw, &len)
                    ? slog_merge(&s, &defaults, sizeof s, settings_blocks, settings_block_count, raw, len)
                    : -1;
    if (taken > 0) {
        settings_from_v12(&s, raw, len);
        if (scope_ilv_foreign(&s.ilv)) {  // made on another unit (a copied flash): not applied, replaced at the next save
            memset(&s.ilv, 0, sizeof s.ilv);
            log_printf("settings: trims of another unit ignored");
        }
        struct ilv_cal ours;
        settings_own_trims(&s, &ours);
        if (scope_ilv_foreign(&ours)) {
            memset(&s.own, 0, sizeof s.own);
            log_printf("settings: our gateware's trims of another unit ignored");
        }
        if (len != sizeof s) {
            log_printf("settings: record of %u bytes, %d blocks taken (this build writes %u)", len, taken,
                       (unsigned)sizeof s);
        }
        apply(&s);
        stored = s;
        log_printf("settings: loaded (screen %s)", modes_name((enum app_mode)s.boot_mode));
    } else {
        thin_stored = 1;
        scope_set_thin(true);  // the one default that isn't its module's boot state; refused under stock's
        stored = defaults;  // nothing written until something changes
        log_printf("settings: defaults (no valid record of version %d)", VERSION);
    }
    seen = stored;
    lines_seen = scpi_lines() + uart_scpi_lines();
    changed_at = lines_at = board_millis();
    return (enum app_mode)stored.boot_mode;
}

enum app_mode settings_init(enum app_mode boot) {
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;  // the cycle counter for save()'s timing
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    open_store();
    return load_settings(boot);
}

FAST void settings_poll(uint32_t now, bool quiet) {
    if (fl) df_busy();  // sees an erase end at once: DFLASH? shows its time
    uint32_t lines = scpi_lines() + uart_scpi_lines();
    if (lines != lines_seen) {
        lines_seen = lines;
        lines_at = now;
    }
    if (now - last_check < CHECK_MS) return;
    last_check = now;
    struct settings cur;
    collect(&cur);
    if (memcmp(&cur, &seen, sizeof cur)) {
        seen = cur;
        changed_at = now;
    }
    if (!memcmp(&cur, &stored, sizeof cur) || now - changed_at < SETTINGS_SAVE_MS || !quiet ||
        now - lines_at < QUIET_MS || (int32_t)(now - retry_at) < 0) {
        return;
    }
    save(&cur, now, false);
}

void settings_flush(void) {
    struct settings cur;
    collect(&cur);
    if (memcmp(&cur, &stored, sizeof cur)) save(&cur, board_millis(), true);
}

void settings_defaults(void) {
    beep_stop();  // the forced save holds the main loop, where beep_poll would end the key's beep
    trigout_set(TRIGOUT_OFF);  // the ramp down goes on by itself
    if (gen_is_on()) gen_output(false);  // the default state, as at boot
    struct settings trims;               // the unit's trims, of both gatewares, are not a user setting
    collect(&trims);
    defaults.ilv = trims.ilv;
    defaults.own = trims.own;
    decode_defaults();  // CAN's input and bit rate too, which the default protocol (Off) doesn't reach
    apply(&defaults);
    struct settings cur;
    collect(&cur);
    log_printf("settings: defaults restored");
    save(&cur, board_millis(), true);
    seen = cur;
}

size_t settings_dflash_report(char *buf, size_t cap) {
    return dflash_report(buf, cap, store_text, spi_hw_hz());
}
