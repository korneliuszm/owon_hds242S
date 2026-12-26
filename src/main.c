// Image 1's boot, then the scope (scope.c, scope_ui.c), the meter (meter.c, meter_ui.c) and the generator
// screen (gen_ui.c) in one image; modes.c switches between them with the Mode key or :MODe.
#include <stddef.h>
#include <stdint.h>

#include "autoset.h"
#include "battery.h"
#include "beep.h"
#include "board.h"
#include "boardmap.h"
#include "cal.h"
#include "debug_scpi.h"
#include "deepread.h"
#include "dflash_etest.h"
#include "handoff.h"
#include "layout.h"
#include "loader_mgr.h"
#include "fpga.h"
#include "fpga_bench.h"
#include "fpgaflash.h"
#include "frame.h"
#include "gateware.h"
#include "gd32f303.h"
#include "gen.h"
#include "gen_scpi.h"
#include "gwfault.h"
#include "gwfault_hw.h"
#include "hot.h"
#include "hw.h"
#include "keyev.h"
#include "keys.h"
#include "lcd.h"
#include "log.h"
#include "power_ui.h"
#include "meter.h"
#include "meter_scpi.h"
#include "meter_ui.h"
#include "menu_scpi.h"
#include "model.h"
#include "modes.h"
#include "osc_scpi.h"
#include "power_scpi.h"
#include "clock.h"
#include "clock_scpi.h"
#include "powermgr.h"
#include "scope.h"
#include "scope_ui.h"
#include "scpi.h"
#include "selfcal.h"
#ifdef BOARD_HDS242S_V12
#include "xy_app.h"
#endif
#include "selfcal_hw.h"
#include "selfcal_scpi.h"
#include "settings.h"
#include "shots.h"
#include "dlog_app.h"
#ifdef BOARD_HDS242S_V12
#include "mbdiag.h"
#else
#define mb_active() false
#endif
#include "slots.h"
#include "logs_app.h"
#include "shots_scpi.h"
#include "timebase.h"
#include "refs.h"
#include "refs_app.h"
#include "ui/gfx.h"
#include "sertrig.h"
#include "trigout.h"
#include "uart_scpi.h"
#include "usb.h"
#include "zoyi_scpi.h"
#ifdef USB_COMPOSITE
#include "usb_comp.h"
#include "usb_info.h"
#include "res.h"
#include "scheme.h"
#endif

#ifndef BOOT_MODE  // the first screen without stored settings; with them, the one last shown (as stock)
#define BOOT_MODE MODE_SCOPE  // cmake -DBOOT_MODE=MODE_METER (or MODE_GEN) for another
#endif
#define IMAGE_MERGED 4U  // status.image: one image with all three screens (was 2 meter, 3 scope)

// Read over SWD to see the image running; pinned at 0x20000004 by ld/app.ld (check build/app.map).
struct status {
    uint32_t magic;  // 0x4F53434D "OSCM" once main has started
    uint32_t loops;
    uint32_t millis;
    uint32_t sysclk;
    uint32_t fpga_ready;  // 1 if reg 0x49 read 1 before the timeout
    uint32_t key_code;    // last non-idle code
    uint32_t key_count;   // presses seen
    uint32_t meter_frames;  // validated U15 frames
    uint32_t meter_bad;     // broken frames (marker seen, rest wrong)
    uint32_t meter_acks;    // 0xBB/0xEE bytes between frames; last one in meter_ack
    uint32_t meter_target;  // enum meter_func asked for
    uint32_t meter_link;    // enum meter_link: 0 starting, 1 ok, 2 heartbeat stalled, 3 down
    uint8_t meter_frame[12];  // bytes 1-9 of the latest frame (after "66 20"), then ack, last sent, busy
    uint32_t inject_key;      // +0x3C: a debugger writes a key number 1-18 (ms << 8: held that long, default 100); main presses it and clears it
    uint32_t image;           // +0x40: 2 meter, 3 scope (bring-up images); 4 all three screens (IMAGE_MERGED)
    uint32_t scope_state;     // +0x44: enum scope_state, 0 stop, 1 auto, 2 trig (from the 0x3E/0x3C reads)
    uint32_t scope_regs;      // +0x48: last 0x3E read (low half), last 0x3C read (high half)
    uint32_t scope_polls;     // +0x4C: status reads so far
    uint32_t scope_trig_polls;  // +0x50: of those, with 0x3C nonzero
    uint32_t scope_minmax;    // +0x54: reg 0x62 CH1 max (low half), 0x63 min (high half), counts
    uint32_t scope_setting;   // +0x58: timebase index (0 5us ... 4 1ms, 5 10ms) | CH1 range << 8 | running << 16
    uint32_t scope_fallbacks;  // +0x5C: SCOPE_FB_* bits
    uint32_t frames;           // +0x60: LCD frames sent
    uint32_t trace_addr;       // +0x64: the scope backend's write trace, (reg << 16) | value per word
    uint32_t trace_count;      // +0x68: words in it
    uint32_t readouts;         // +0x6C: screen readouts (:DEBug:WAVe:SCReen<n>?) done
    uint32_t readout_timeouts;  // +0x70: of those requested, given up waiting for reg 0x3B
    uint32_t readout_wait_ms;   // +0x74: the last one's wait for 0x3B
    uint32_t trigger;           // +0x78: source (1, 2) | enum scope_edge << 8 | sweep << 16 (0 auto, 1 normal, 2 single)
    int32_t trigger_mv;         // +0x7C: level of the source channel
    uint32_t channels;          // +0x80: bit 0 CH1 on, bit 1 CH2 on | CH2 range << 8
    uint32_t run_led;           // +0x84: 1 while PB9 is driven low (the key light green)
    uint32_t flush_us;          // +0x88: the last frame, painted and sent band by band (frame.c), microseconds
    uint32_t ui_state;          // +0x8C: image 3: menu depth | editing << 7 | selected item id << 16; 0 closed
    int32_t battery_raw;        // +0x90: averaged PC5 counts, -1 unknown
    int32_t battery_mv;         // +0x94: cell voltage (raised ~0.1 V while charging), -1 unknown
    uint32_t mode;              // +0x98: enum app_mode, 0 scope, 1 meter, 2 generator
    uint32_t mode_switches;     // +0x9C: screen switches since boot (Mode key or :MODe)
};
_Static_assert(offsetof(struct status, inject_key) == 0x3C, "inject_key moved: tools write 0x20000040");
_Static_assert(offsetof(struct status, trace_count) == 0x68, "status layout changed");
_Static_assert(offsetof(struct status, run_led) == 0x84, "status layout changed");
_Static_assert(offsetof(struct status, ui_state) == 0x8C, "status layout changed");
_Static_assert(offsetof(struct status, battery_mv) == 0x94, "status layout changed");
_Static_assert(offsetof(struct status, mode_switches) == 0x9C, "status layout changed");
volatile struct status status;

// ---- Meter ----

static void meter_update_status(void) {
    struct meter_reading r;
    struct meter_stats st;
    meter_stats(&st);
    status.meter_frames = st.frames;
    status.meter_bad = st.bad;
    status.meter_acks = st.acks;
    status.meter_target = meter_target();
    status.meter_link = meter_link();
    if (meter_latest(&r)) {
        for (int i = 0; i < METER_FRAME_LEN; i++) status.meter_frame[i] = r.raw[i];
    }
    status.meter_frame[9] = st.last_ack;
    status.meter_frame[10] = st.last_sent;
    status.meter_frame[11] = meter_busy();
    status.ui_state = modes_ui_state();  // the shown screen's menu (this runs in every mode)
}

// ---- Oscilloscope (screen and keys in scope_ui.c) ----

static void scope_update_status(void) {
    struct scope_info si;
    scope_info(&si);
    status.scope_state = si.state;
    status.scope_regs = si.r3e | ((uint32_t)si.r3c << 16);
    status.scope_polls = si.polls;
    status.scope_trig_polls = si.trig_polls;
    status.scope_minmax = (uint16_t)si.max | ((uint32_t)(uint16_t)si.min << 16);
    status.scope_setting = timebase_nearest(si.timebase) | ((uint32_t)si.range << 8) | ((uint32_t)si.running << 16);
    status.scope_fallbacks = si.fallbacks;
    status.readouts = si.readouts;
    status.readout_timeouts = si.readout_timeouts;
    status.readout_wait_ms = si.readout_wait_ms;
    uint32_t n;
    scope_trace(&n);
    status.trace_count = n;
    struct scope_trigger t;
    struct scope_channel c1, c2;
    scope_trigger(&t);
    scope_channel(1, &c1);
    scope_channel(2, &c2);
    status.trigger = t.source | ((uint32_t)t.edge << 8) | ((uint32_t)t.sweep << 16);
    status.trigger_mv = t.level_mv;
    status.channels = (c1.on ? 1U : 0U) | (c2.on ? 2U : 0U) | ((uint32_t)c2.range << 8);
    status.flush_us = scope_ui_flush_us();
}

static void scope_log(void) {
    struct scope_info si;
    scope_info(&si);
    log_printf("scope %s (%s) %s CH1 %s: 3E=%04X 3C=%04X max %d min %d polls %lu trig %lu frames %lu",
               scope_state_name(si.state), si.running ? "run" : "stop", scope_timebase_name(), scope_vdiv_name(),
               si.r3e, si.r3c, si.max, si.min, si.polls, si.trig_polls, status.frames);
}

// ---- SCPI over USB (OpenOSC's command names; tools/host/hds25s.py) ----

// A bench build says so in *IDN? (CMakeLists.txt BENCH_E6, BENCH_GROUPS: the groups' mask in hex, BENCH_LOCKED, BENCH_COLD_SLOW)
#if BENCH_E6
#define VERSION_E6 "+bench-e6"
#else
#define VERSION_E6 ""
#endif
#ifdef BENCH_GROUPS_TAG
#define VERSION_G "+bench-g" BENCH_GROUPS_TAG
#else
#define VERSION_G ""
#endif
#if BENCH_LOCKED
#define VERSION_L "+bench-locked"
#else
#define VERSION_L ""
#endif
#if BENCH_COLD_SLOW
#define VERSION_C "+bench-cold"
#else
#define VERSION_C ""
#endif
#define VERSION "0.26.0" VERSION_E6 VERSION_G VERSION_L VERSION_C

static bool loader_requested, uart_loader_requested;

// Into a loader through a jump: every output and DMA off first, since the loader drives nothing, and the self
// calibration's settings and trims back
SLOW static __attribute__((noreturn)) void leave_for_loader(uint32_t base, uint32_t mailbox) {
#ifdef BOARD_HDS242S_V12
    xy_app_cancel();    // the component tester's borrowed settings back first
#endif
    selfcal_cancel();
    beep_stop();                         // beep_poll ends a sound only in this loop
    trigout_end();                       // Gen Out lent to the trigger's pulse: ramped down and given back
    if (gen_is_on()) gen_output(false);  // the loader drives nothing: leave the output off
    fpga_bench_end();                    // a bench hold (ADC phase, position) back to the scope's own first
    scope_relay_release();               // nor the relay pulse (400 ms at most) held on
    uart_link_stop_tx();     // DMA0 channel 3
    DMA_CHCTL(DMA0, 4) = 0;  // USART0's receive ring is the loader's RAM until it starts its own (review P1)
    ff_leave();              // the SPI1 pins to the FPGA; a write cut here is as safe as a power cut
    gateware_reload();       // if that is why we leave
    handoff_jump(base, mailbox);
}

// :SYSTem:LOADer: into the resident loader for an update (main loop, after this line), through stage 0
static int s_loader(const scpi_req_t *req) {
    (void)req;
    if (!loader_mgr_ready()) return SCPI_ERR_EXEC;  // no loader slot boots (installed without one)
    loader_requested = true;
    return SCPI_OK;
}

static const scpi_cmd_t loader_cmd[] = {{":SYSTem:LOADer", s_loader, NULL, NULL}};

static struct model model;  // kept: *IDN? and INFO.TXT point at its name

static bool power_on;  // this start was the scope being switched on, not a jump from the loader

// Every command set in every mode, as stock's table; meter changes are refused off the meter screen (meter.c)
SLOW static void usb_start(void) {
    scpi_init(usb_serial(), VERSION);
    model_parse(CAL_REC, &model);
    scpi_set_model(model.name);
    log_printf("model %s%s", model.name, model.known ? "" : " (assumed: the record names no model of ours)");
    meter_scpi_register();  // first, as OpenOSC's DMM profile: AUTO is the meter's (AUToscale matches it as a prefix)
    zoyi_scpi_register(VERSION, &status.inject_key);
    gen_scpi_register();    // SOURce:*, OUTPut
#ifdef USB_COMPOSITE
    chan_block_cmd(&gen_scpi_arb_block);  // SOUR:ARB:DATA's block over USB (scpi_chan.c)
#endif
    modes_scpi_register();  // the decode gate
    osc_scpi_register();
    menu_scpi_register();   // menu settings OpenOSC has no command for
    debug_scpi_register(&status, sizeof status, &status.inject_key);  // :KEY, :DEBug:*, DISP:DATA?
    power_scpi_register();  // SYST:POW:TIM, SYST:DISP:TIM, SYST:DISP:DIM
    clock_scpi_register();  // SYST:DATE, SYST:TIME, SYST:TZON, SYST:CLOC:SYNC?
    selfcal_scpi_register();  // :SYSTem:TRIM:*
    shots_scpi_register();    // :SAVe:SHOT:*
    refs_scpi_register();     // :REFerence*
    sertrig_scpi_register();  // :TRIGger:UART:*, :TRIGger:I2C:*
    SCPI_REGISTER(loader_cmd);
    loader_mgr_register();  // :SYSTem:LOADer:UPDate|SLOTs?, :DEBug:LOADer:CUT
    gateware_init(power_on);  // :SYSTem:GATEware:*
    gwfault_scpi_register();  // :DEBug:GATEware:FAULt
#ifdef USB_COMPOSITE  // the drive and the serial port: usb_comp.c, docs/internals.md "Composite USB"
    usb_info_init(model.name, VERSION);
    _Static_assert(CALBIN_SIZE == 12288U, "CAL.BIN's size (vfat.h VFAT_CAL_SIZE)");
    struct usbfs_cfg drive = {.cal = (const uint8_t *)(uintptr_t)boardmap()->calbin, .info = usb_info_text, .settings = settings_text,
                              .refresh = usb_info_refresh, .volume_id = 2166136261U};
    for (const char *c = usb_serial(); *c; c++) drive.volume_id = (drive.volume_id ^ (uint8_t)*c) * 16777619U;  // FNV-1a of the serial
    usb_composite_files(&drive);
#endif
    log_printf("usb %s, serial %s", usb_init() ? "started" : "NOT started (clock check)", usb_serial());
}

// ---- Shared ----

// One event from the key layer (keyev.c): a tap acts on press, a hold or repeat is another event after it.
// A press that only woke the dimmed screen does nothing, and nor do its hold and repeats; an injected one acts.
// FAST, though main.c is hot: a function of its own, so its log lines stay in the .rodata.str* that HOT_PINS keeps fast
FAST static void key_event(keyev_t *kev, const keyev_event_t *ev, uint16_t code, uint32_t now) {
    // A host's paused record: the key acts on the running scope, or on the paused one while a reply still reads from it
    // (scope.c ends the pause where it must); Play's Stop keeps that record (zoyi_scpi.c before_set)
    if (ev->key != KEY_PLAY) zoyi_scpi_key();
    switch (ev->type) {
    case KEYEV_PRESS:
        if (ev->injected) {
            log_printf("key %d injected", ev->key);
            powermgr_activity(now);
        } else {
            status.key_count++;
            status.key_code = code;
            beep_key(now);  // physical keys only: injected ones are tests
            log_printf("key %d code 0x%03X", ev->key, code);
            if (powermgr_key(now)) {
                keyev_cancel(kev);
                return;
            }
        }
        modes_key(ev->key, now);
        break;
    case KEYEV_HOLD:
        powermgr_activity(now);
        modes_key_hold(ev->key, now);
        break;
    case KEYEV_REPEAT:
        powermgr_activity(now);
        modes_key_repeat(ev->key, ev->n, now);
        break;
    case KEYEV_RELEASE:
        if (!ev->muted) modes_key_release(ev->key, ev->n, now);
        break;
    default: break;
    }
}

// Every way off ends here: the last frame (none if TITLE is null), a pending settings change written, then the power
// hold released
SLOW static void power_off(const char *why, const char *title) {
    log_printf("power off: %s", why);  // only read if a poll lands before the rail drops
    autoset_cancel();  // else the settings written below would be their temporary ones
#ifdef BOARD_HDS242S_V12
    xy_app_cancel();    // the component tester's borrowed settings back first
#endif
    selfcal_cancel();
    trigout_end();     // Gen Out ramped down, or it would jump
    shots_abort();     // the last frame is drawn over the one a save holds
    if (title) power_ui_final(title);
    settings_flush();
    board_power_off();
}

// Reset flags as the bootloader left them (it doesn't clear them, likely); cleared so the next boot shows its own.
SLOW static void log_reset_cause(void) {
    uint32_t r = RCU_RSTSCK;
    power_on = r & RCU_RSTSCK_PORRSTF;
    log_printf("reset flags 0x%08lX:%s%s%s%s%s%s", r, r & RCU_RSTSCK_PORRSTF ? " power" : "",
               r & RCU_RSTSCK_EPRSTF ? " pin" : "", r & RCU_RSTSCK_SWRSTF ? " software" : "",
               r & RCU_RSTSCK_FWDGTRSTF ? " watchdog" : "", r & RCU_RSTSCK_WWDGTRSTF ? " window-watchdog" : "",
               r & RCU_RSTSCK_LPRSTF ? " low-power" : "");
    RCU_RSTSCK |= RCU_RSTSCK_RSTFC;
}

// Between a frame's bands: the bridge's bytes into the line queue (a frame blocks up to about 15 ms; the 2 KB receive
// ring fills in 14 ms at the link's full rate)
static uint32_t cycles(void) { return DWT->CYCCNT; }
static struct frame_hw frame_hw = {uart_link_poll, cycles, 1};

SLOW static void frame_start(void) {
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    frame_hw.cycles_per_us = rcu_ck_sys() / 1000000U;
    frame_init(&frame_hw);
}

// The board as boardmap.c found it. The MCU's flash size in KB (0x1FFFF7E0: 512 and 1024 on units of the two) is only told
SLOW static void log_board(void) {
    const struct boardmap *b = boardmap();
    unsigned kb = *(const volatile uint16_t *)0x1FFFF7E0U;
    log_printf("%s board: stage 0 V%lu at 0x%08lX, MCU with %u KB%s", b->is_1m ? "1 MB" : "512 KB",
               (unsigned long)boardmap_stage0_version(SLOTS_MEM, b), (unsigned long)b->stage0_base, kb,
               kb == (b->is_1m ? 1024U : 512U) ? "" : ": NOT this board's");
}

int main(void) {
    board_power_hold();
    board_watchdog_feed();
    loader_mgr_mailbox(MAILBOX[0], MAILBOX[1]);  // which slot's loader started us (V11 on; review C9)
    MAILBOX[0] = MAILBOX[1] = 0;
    uart_link_init();  // early: the bridge sleeps while the scope's TX line is low
    keys_init();
    board_tick_start();
    status.magic = 0x4F53434DU;
    status.image = IMAGE_MERGED;
    status.sysclk = rcu_ck_sys();
    log_printf("FreeHDS %s (scope, meter, generator), boot mode %s, sysclk %lu Hz, apb1 %lu Hz", VERSION,
               modes_name(BOOT_MODE), status.sysclk, rcu_ck_apb1());
    log_board();
    log_reset_cause();
    battery_init();
    status.battery_raw = status.battery_mv = -1;

    fpga_bus_init();
    uint32_t t0 = board_millis();
    status.fpga_ready = fpga_wait_ready(3000U);
    log_printf("fpga %s after %lu ms", status.fpga_ready ? "ready" : "NOT ready", board_millis() - t0);
    lcd_init();
    frame_start();
    log_printf("lcd up");
    scope_init();  // the scope's setup at every boot, as stock's (boot_check); running in Auto
    gen_set_group(scope_gen_group());
    gen_init();
    selfcal_hw_init();
    uint32_t n;
    status.trace_addr = (uint32_t)(uintptr_t)scope_trace(&n);
    status.trace_count = n;
    usb_start();
    // Stored settings over the modules' boot state (the defaults), the meter's function before modes_init
    enum app_mode boot = settings_init(BOOT_MODE);
    scope_settled();  // ours: the attenuators to the stored ranges, only where they differ from the lines
    shots_init(&debug_screen_hw, (uint8_t *)deep_buffer(), scheme_palette, modes_palette_cd);  // after the settings opened the data flash
    refs_init();
    logs_app_init();  // the meter log and the waveform records
#ifdef BOARD_HDS242S_V12
    mb_reset();  // explicitly initialise the NOLOAD statistics in RAM2
#endif
    dlog_app_init();  // the decode log
    modes_init(boot, VERSION);  // after usb_start: the screen shows the USB state
    powermgr_init(board_millis());
    gwfault_hw_init();
    status.mode = modes_current();

    uint32_t last_draw = 0, last_log = 0;
    int power_armed = 0;
    keyev_t kev;
    keyev_init(&kev);
    for (;;) {
        board_watchdog_feed();
        beep_poll(board_millis());
        if (res_usb_may_read()) usb_poll();  // one link at a time owns the record buffer (res.c)
        uart_link_poll();  // what the DMA has received from the bridge
        uart_scpi_poll(res_uart_may_read());
        if (uart_scpi_take_loader_request()) {  // over USART0 (BLE): the loader listens there too
            if (loader_mgr_ready()) uart_loader_requested = true;
            else log_printf("no loader installed: :SYSTem:LOADer ignored");
        }
        if ((loader_requested && !usb_tx_busy()) || (uart_loader_requested && !uart_scpi_busy())) {
            log_printf("into the loader (%s)", loader_requested ? "USB" : "UART");
            leave_for_loader(boardmap()->stage0_base, loader_requested ? MAILBOX_LOADER : MAILBOX_LOADER_UART);
        }
        if (!res_replying() && gateware_reload_due()) {
            log_printf("the FPGA loads again, then we start over");
            autoset_cancel();  // as power_off: their temporary settings aren't the ones to keep
#ifdef BOARD_HDS242S_V12
            xy_app_cancel();    // the component tester's borrowed settings back first
#endif
            selfcal_cancel();
            scope_relay_release();  // no relay pulse held through the write
            settings_flush();       // nothing changed just before is lost: the reload no longer waits for a quiet moment
            leave_for_loader(boardmap()->stage0_base, 0);
        }
        gateware_poll();
        gen_poll();
        trigout_poll();
        sertrig_poll();
        gwfault_poll(board_millis());  // our gateware's registers lost: set up again, the generator off
        uint32_t now = board_millis();
        status.loops++;
        status.millis = now;
        battery_poll(now);
        status.battery_raw = battery_raw();
        status.battery_mv = battery_mv();
        modes_poll(now);  // U15, the scope's status reads and the run light
        zoyi_scpi_poll(now);  // a record lease no read has used for a while ends

        uint16_t code = keys_code();
        uint32_t inj = status.inject_key;  // from SWD or :KEY / :SYSTem:KEY: key | ms << 8, for unattended tests
        if (inj) {
            if ((inj & 0xFFU) < 1U || (inj & 0xFFU) > KEYEV_KEYS) status.inject_key = 0;
            else if (keyev_inject(&kev, (int)(inj & 0xFFU), inj >> 8 & 0xFFFFU, now)) status.inject_key = 0;
        }
        keyev_event_t kev_ev;
        while (keyev_poll(&kev, code != KEYS_IDLE ? keys_number(code) : 0, now, &kev_ev)) {
            key_event(&kev, &kev_ev, code, now);
        }

        // The Save key's write holds the frame (shots.c): drawn again when it is done, with its toast
        shots_poll(now);
        refs_poll(!shots_active());  // a screenshot's writes go first
        clock_poll(now);
        logs_app_poll(now, modes_current() == MODE_SCOPE, modes_current() == MODE_METER);
        dlog_app_poll(now);
#ifdef BOARD_HDS242S_V12
        mb_poll(modes_current() == MODE_SCOPE);
#endif
        char shot_msg[24];
        if (shots_take_message(shot_msg, sizeof shot_msg)) modes_toast(shot_msg, now);
        if (logs_app_take_message(shot_msg, sizeof shot_msg)) modes_toast(shot_msg, now);

        // Shown screen, on change, <= 20 Hz, when nothing holds it (res.c)
        if (res_may_draw() && modes_draw(now)) status.frames++;
        if (status.frames) powermgr_frame_shown();
        enum app_mode m = modes_current();
        if (status.mode != m) {  // by key or :MODe
            status.mode = m;
            status.mode_switches++;
        }
        status.run_led = modes_run_led();
        if (now - last_draw >= 200U) {
            if (m == MODE_SCOPE) scope_update_status();
            meter_update_status();  // link counters in every mode
            last_draw = now;
        }
        if (now - last_log >= 1000U) {
            if (m == MODE_SCOPE) scope_log();
            else if (m == MODE_METER) meter_ui_log();
            last_log = now;
        }

        // The key that switched the scope on may still be down: arm power-off only after a release.
        bool key = board_power_key();
        if (!key) power_armed = 1;
        if (key && power_armed && shots_busy()) shots_abort();  // the power box draws into the frame
        if (key && power_armed) powermgr_activity(now);
        if (power_ui_poll(key && power_armed, now, PM_HOLD_MS)) {
            powermgr_blank();  // the hold is done: dark at once (OpenOSC #245), the settings are written unseen
            power_off("power key", 0);
        }

        // Auto-off waits while a host has configured USB, the generator drives its output, a log or the limit alarm runs
        enum pm_event pe = powermgr_poll(now, battery_mv(), usb_configured() || gen_is_on() || selfcal_active() || logs_app_meter_log() ||
                                                                dlog_app_on() || mb_active() || meter_ui_alarm_watching() || gateware_busy());
        if (pe == PM_BATTERY_WARN) modes_toast("Battery low", now);
        else if (pe == PM_AUTO_OFF) power_off("auto off", "Powering off");
        else if (pe == PM_BATTERY_OFF) power_off("battery low", "Battery low");

        // A flash write stalls the CPU (an erase up to 800 ms): not while a key is down or a loader is asked for
        bool quiet = code == KEYS_IDLE && !key && !loader_requested && !uart_loader_requested && res_flash_may_write();
#ifdef BOARD_HDS242S_V12
        settings_poll(now, quiet && !xy_app_borrowing());  // never the tester's borrowed settings
#else
        settings_poll(now, quiet);
#endif
        dflash_etest_poll();  // :DEBug:DFLASH:ETEST: a polled erase soak, a small step a pass
        loader_mgr_poll(now, quiet, battery_mv(), usb_configured());  // keeps the loader slots current
        board_idle();  // USB, USART0 and the 1 ms tick wake it
    }
}
