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
#include "genwave.h"
#include "hw.h"
#include "ilv.h"
#include "layout.h"
#include "log.h"
#include "logs_app.h"
#include "mlog.h"
#include "meter_ui.h"
#include "uart_scpi.h"
#include "meter.h"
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

#define VERSION SETTINGS_VERSION  // settings_record.h: changed whenever struct settings changes
#define CHECK_MS 250U       // compare with the stored copy this often
#define QUIET_MS 1000U      // no command line over USB or USART0 for this long before a write
#define RETRY_MS 60000U     // after a failed write
#define BUSY_MAX_MS 3000U   // a ring save still waiting on an erase after this long has failed

static struct settings defaults, stored, seen;
static uint32_t changed_at, last_check, retry_at, lines_seen, lines_at;
static struct busy_wait busy;

static const struct slog_flash *fl;  // the data flash's settings ring; NULL without the chip: nothing is kept
static const char *store_text = "none (data flash unusable, nothing is kept)";

static unsigned probe_idx(unsigned factor) { return factor >= 1000 ? 3 : factor >= 100 ? 2 : factor >= 10 ? 1 : 0; }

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
    s->timebase = si.timebase;
    s->ch1_range = c1.range;
    s->ch2_range = c2.range;
    s->ch2_on = c2.on;
    s->trig_source = t.source;
    s->trig_falling = t.falling;
    s->trig_sweep = (uint8_t)t.sweep;
    s->trig_ac = t.ac;
    struct scope_channel src;  // the source's V/div at the tip (the probe is kept apart, `probe[]`)
    scope_channel(t.source, &src);
    s->trig_mv = settings_level_pack(t.level_uv, (long)scope_range_mv(src.range) * src.probe);
    s->hoff = scope_hoff_setting();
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
    s->dim = (uint8_t)powermgr_dim();
    s->autooff = (uint8_t)powermgr_autooff();
    s->meter_func = (uint8_t)meter_saved_func();
    s->gen_shape = (uint8_t)(gen_shape_now() == GEN_ARB ? GEN_SINE : gen_shape_now());  // older builds take sine
    settings_set_arb(s, (uint8_t)((gen_shape_now() == GEN_ARB ? SETTINGS_ARB_ON : 0U) | (unsigned)gen_arb()));
    s->gen_duty = (uint8_t)gen_duty();
    s->gen_symmetry = (uint8_t)gen_symmetry();
    s->gen_freq_hz = gen_freq();
    s->gen_amp_mv = (int32_t)gen_amplitude_mv();
    s->gen_offset_mv = (int32_t)gen_offset_mv();
    settings_set_dec_proto(s, (uint8_t)decode_proto(), decode_rx());
    s->dec_source = (uint8_t)decode_source();
    s->dec_baud = decode_baud();
    s->dec_radix = (uint8_t)decode_radix();
    s->ilv = *scope_ilv();
    s->trend_span = meter_ui_trend_span();
    s->hv_off = !meter_ui_hv_on();
    s->hv_dc = (uint8_t)(meter_ui_hv_volts(false) == METER_HV_DC ? 0U : meter_ui_hv_volts(false));  // 0: the default
    s->hv_ac = (uint8_t)(meter_ui_hv_volts(true) == METER_HV_AC ? 0U : meter_ui_hv_volts(true));
    s->hv_colour = (uint8_t)meter_ui_hv_colour();
    s->meter_dbm = (uint8_t)meter_ui_dbm_ref();
    s->meter_diode = meter_diode_beep();
    s->probe[0] = (uint8_t)(1 + probe_idx(c1.probe));
    s->probe[1] = (uint8_t)(1 + probe_idx(c2.probe));
    s->input[0] = c1.input;
    s->input[1] = c2.input;
    s->flags = (uint8_t)((c1.bwl ? SETTINGS_F_BWL1 : 0U) | (c2.bwl ? SETTINGS_F_BWL2 : 0U) |
                         (scope_ui_grid() ? 0U : SETTINGS_F_NO_GRID) | (beep_enabled() ? SETTINGS_F_BEEP : 0U) |
                         (unsigned)scope_roll_mode() << SETTINGS_F_ROLL_SHIFT | (scope_peak() ? SETTINGS_F_PEAK : 0U));
    s->disp = (uint8_t)((scope_ui_span_record() ? SETTINGS_D_SPAN_RECORD : 0U) | ((unsigned)powermgr_wake() & SETTINGS_D_WAKE_MASK));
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
    tw_kv(w, "timebase", scope_timebase_name_of(s.timebase));
    tw_kvi(w, "horizontal_offset_columns", s.hoff);
    for (unsigned c = 0; c < 2; c++) {
        char k[24] = "ch1_";
        k[2] = (char)('1' + c);
        static const char *const inputs[] = {"dc", "ac", "gnd"};
        const char *name[] = {"vdiv", "probe", "on", "coupling", "bw_limit"};
        unsigned range = c ? s.ch2_range : s.ch1_range;
        for (unsigned i = 0; i < 5; i++) {
            unsigned n = 4;
            for (const char *p = name[i]; *p; p++) k[n++] = *p;
            k[n] = 0;
            if (i == 0) tw_kv(w, k, scope_range_name((int)range));
            else if (i == 1) tw_kvu(w, k, s.probe[c] >= 1 && s.probe[c] <= 4 ? factors[s.probe[c] - 1] : 0);
            else if (i == 2) tw_kv(w, k, c == 0 || s.ch2_on ? "yes" : "no");
            else if (i == 3) tw_kv(w, k, inputs[s.input[c] <= 2 ? s.input[c] : 0]);
            else tw_kv(w, k, s.flags & (c ? SETTINGS_F_BWL2 : SETTINGS_F_BWL1) ? "yes" : "no");
        }
    }
    tw_kvu(w, "trigger_source", s.trig_source);
    tw_kv(w, "trigger_edge", s.trig_falling ? "falling" : "rising");
    tw_kv(w, "trigger_sweep", sweeps[s.trig_sweep > 2 ? 0 : s.trig_sweep]);
    tw_kv(w, "trigger_coupling", s.trig_ac ? "ac" : "dc");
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
    tw_kv(w, "generator_shape", arb & SETTINGS_ARB_ON ? "library" : shapes[s.gen_shape > 3 ? 0 : s.gen_shape]);
    tw_kv(w, "generator_library_shape", genwave_names[arb & SETTINGS_ARB_WAVE]);
    tw_kvu(w, "generator_hz", (uint32_t)s.gen_freq_hz);
    tw_kvi(w, "generator_amplitude_mv", s.gen_amp_mv);
    tw_kvi(w, "generator_offset_mv", s.gen_offset_mv);
    tw_kv(w, "generator_load", settings_more(&s) & SETTINGS_M_GEN_LOAD ? "50_ohm" : "high_z");
    tw_kvu(w, "generator_duty_pct", s.gen_duty);
    tw_kvu(w, "generator_symmetry_pct", s.gen_symmetry);
    tw_kvu(w, "meter_function", s.meter_func);
    tw_kvu(w, "meter_trend_span", s.trend_span);
    tw_kvu(w, "meter_warning", !s.hv_off);
    tw_kvu(w, "meter_warning_dc_v", s.hv_dc ? s.hv_dc : METER_HV_DC);
    tw_kvu(w, "meter_warning_ac_v", s.hv_ac ? s.hv_ac : METER_HV_AC);
    tw_kvu(w, "meter_warning_colour", s.hv_colour);
    tw_kvu(w, "meter_dbm_ohms", meterfmt_dbm_ohms(s.meter_dbm));  // 0: off
    tw_kv(w, "meter_diode_beep", s.meter_diode == 1 ? "on" : "off");
    tw_kv(w, "decode_protocol", protos[settings_dec_proto(&s)]);  // core and dec_ext checked: below DECODE_PROTOS
    tw_kvu(w, "decode_source", s.dec_source);
    tw_kv(w, "decode_input", settings_dec_rx(&s) ? "receiver" : "difference");
    tw_kvu(w, "decode_baud", s.dec_baud);
    tw_kv(w, "decode_show_as", s.dec_radix == DECODE_ASCII ? "ascii" : s.dec_radix == DECODE_DEC ? "dec" : "hex");
    tw_kvu(w, "brightness", s.brightness);
    tw_kvu(w, "dim_choice", s.dim);
    tw_kvu(w, "auto_off_choice", s.autooff);
    tw_kv(w, "wake_on", (const char *const[]){"keys", "meter", "scope", "both"}[s.disp & SETTINGS_D_WAKE_MASK]);
    static const char *const rolls[] = {"auto", "roll", "normal", "?"};
    tw_kv(w, "timebase_mode", rolls[(s.flags & SETTINGS_F_ROLL_MASK) >> SETTINGS_F_ROLL_SHIFT]);
    tw_kv(w, "acquire_mode", s.flags & SETTINGS_F_PEAK ? "peak" : "sample");
    tw_kv(w, "measure_span", s.disp & SETTINGS_D_SPAN_RECORD ? "record" : "screen");
    tw_kv(w, "grid", s.flags & SETTINGS_F_NO_GRID ? "off" : "on");
    tw_kv(w, "key_beep", s.flags & SETTINGS_F_BEEP ? "on" : "off");
    tw_kv(w, "colours", settings_more(&s) & SETTINGS_M_CONTRAST ? "high_contrast" : "standard");
}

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
    scope_channel(1, &c);
    if (s->ch1_range != c.range) scope_set_range_ch(1, s->ch1_range);
    scope_channel(2, &c);
    if (s->ch2_range != c.range) scope_set_range_ch(2, s->ch2_range);
    enum scope_roll roll = (enum scope_roll)((s->flags & SETTINGS_F_ROLL_MASK) >> SETTINGS_F_ROLL_SHIFT);
    if (roll != scope_roll_mode()) scope_set_roll(roll);  // before the timebase and position: it decides the window
    bool peak = (s->flags & SETTINGS_F_PEAK) != 0;
    if (peak != scope_peak()) scope_set_peak(peak);
    scope_info(&si);
    unsigned tb = s->timebase < scope_timebase_count() ? s->timebase : scope_timebase_count() - 1U;  // 20-1000 s: 10 s
    int32_t hoff = tb == s->timebase ? s->hoff : 0;
    if (tb != si.timebase) scope_set_timebase(tb);
    if (hoff != scope_hoff_setting()) scope_hoff_restore(hoff);  // after the timebase: columns at that one
    scope_trigger(&t);
    if (s->trig_source != t.source) scope_set_source(s->trig_source);
    scope_trigger(&t);
    if (s->trig_falling != t.falling) scope_set_edge(s->trig_falling);
    if (s->trig_ac != t.ac) scope_set_coupling(s->trig_ac);  // before the level: one is kept per coupling
    scope_trigger(&t);
    scope_channel(t.source, &c);
    int64_t uv = settings_level_unpack(s->trig_mv, (long)scope_range_mv(c.range) * c.probe);
    if (uv != t.level_uv) scope_set_trigger_uv(uv);
    if (s->trig_sweep != t.sweep) scope_set_sweep((enum scope_sweep)s->trig_sweep);
    scope_ui_set_prefs((uint16_t)(s->meas_on | s->meas_more << SETTINGS_MEAS_CORE), s->meas_ch, s->readouts);
    scope_ui_set_meas_both(s->meas_both != 0);
    refs_app_restore(settings_refs(s));

    powermgr_set_brightness(s->brightness);
    powermgr_set_dim(s->dim);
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
    gen_select_shape(settings_arb(s) & SETTINGS_ARB_ON ? GEN_ARB : (enum gen_shape)s->gen_shape);

    decode_set_proto((enum decode_proto)settings_dec_proto(s));
    decode_set_rx(settings_dec_rx(s));
    decode_set_source(s->dec_source);
    decode_set_baud(s->dec_baud);
    decode_set_radix((enum decode_radix)s->dec_radix);
    if (memcmp(&s->ilv, scope_ilv(), sizeof s->ilv)) scope_set_ilv(&s->ilv);
    meter_ui_set_trend_span(s->trend_span);
    meter_ui_set_hv_on(!s->hv_off);
    meter_ui_set_hv_volts(false, s->hv_dc ? s->hv_dc : METER_HV_DC);
    meter_ui_set_hv_volts(true, s->hv_ac ? s->hv_ac : METER_HV_AC);
    meter_ui_set_hv_colour(s->hv_colour);
    if (!meter_ui_set_dbm_ref(s->meter_dbm)) meter_ui_set_dbm_ref(0);
    meter_set_diode_beep(s->meter_diode == 1);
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
        uint8_t rec[SLOG_MAX];
        uint16_t ver, len;
        fl = df_ring();
        store_text = slog_read_newest(fl, &ver, rec, sizeof rec, &len) ? "data flash ring" : "data flash ring (empty)";
    }
    log_printf("settings: from the %s", store_text);
}

static __attribute__((noinline)) enum app_mode load_settings(enum app_mode boot) {
    collect(&defaults);  // the modules' boot state
    defaults.boot_mode = (uint8_t)boot;
    defaults.meter_func = METER_DCV;
    struct settings s;
    uint8_t raw[SLOG_MAX];
    uint16_t len = 0;
    int taken = fl && slog_read_any(fl, VERSION, raw, sizeof raw, &len)
                    ? slog_merge(&s, &defaults, sizeof s, settings_blocks, settings_block_count, raw, len)
                    : -1;
    if (taken > 0) {
        if (scope_ilv_foreign(&s.ilv)) {  // made on another unit (a copied flash): not applied, replaced at the next save
            memset(&s.ilv, 0, sizeof s.ilv);
            log_printf("settings: trims of another unit ignored");
        }
        if (len != sizeof s) {
            log_printf("settings: record of %u bytes, %d blocks taken (this build writes %u)", len, taken,
                       (unsigned)sizeof s);
        }
        apply(&s);
        stored = s;
        log_printf("settings: loaded (screen %s)", modes_name((enum app_mode)s.boot_mode));
    } else {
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

void settings_poll(uint32_t now, bool quiet) {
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
    if (gen_is_on()) gen_output(false);  // the default state, as at boot
    defaults.ilv = *scope_ilv();         // the unit's trims are not a user setting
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
