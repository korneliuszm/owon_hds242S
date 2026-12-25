#include "gateware.h"

#include "autoset.h"
#include "battery.h"
#include "board.h"
#include "cal.h"
#include "fpga.h"
#include "fpgaflash.h"
#include "gateware_scpi.h"
#include "gateware_ui.h"
#include "gen.h"
#include "gd32f303.h"
#include "gwauto.h"
#include "gwinstall.h"
#include "gwstore.h"
#include "hot.h"
#include "hw.h"
#include "keys.h"
#include "loader_mgr.h"
#include "log.h"
#include "logs_app.h"
#include "model.h"
#include "modes.h"
#include "pinmap.h"
#include "power_ui.h"
#include "res.h"
#include "scope.h"
#include "scope_hw.h"
#include "scpi.h"
#include "scrpng.h"
#include "selfcal.h"
#include "shots.h"
#include "spi1_hw.h"
#include "uart_scpi.h"
#include "usb.h"
#include "waves.h"

// docs/gateware-registers.md, gateware/rtl/fh_regs.vh
#define FH_BUILD 0x06U
#define FH_REBOOT_ADDR 0x0AU
#define FH_REBOOT_KEY 0x0BU

static int reload_from = -1;

static enum gw_running running(void) {
    for (int i = 0; i < 256; i++) (void)fpga_read(FPGA_READY);  // 40 us: lines nobody drives settle to their pull-ups
    if (fpga_read(FPGA_READY) != 1U) return GW_NONE;
    return scope_hw_read_ours() ? GW_FREEHDS : GW_STOCK;
}

static bool power_ok(void) { return usb_configured() || battery_mv() >= LOADER_MIN_MV; }

// --- pinmap.c's lines ---

// PD0-15: D2 D3 - - NOE NWE - NE D13 D14 D15 A16 A17 A18 D0 D1; PE2-15: A23 A19 A20 A21 A22 D4-D12
#define PD_BUS 0xFFB3U
#define PE_BUS 0xFFFCU
#define PD_DATA 0xC703U
#define PE_DATA 0xFF80U

void hw_put(uint32_t l) {  // shifts, not a loop: a code's shortest phase is 1.5 us
    uint32_t d = (l >> 2 & 3U) | (l >> 25 & 3U) << 4 | (l >> 24 & 1U) << 7 | (l >> 13 & 7U) << 8 | (l >> 16 & 7U) << 11 |
                 (l & 3U) << 14;
    uint32_t e = (l >> 23 & 1U) << 2 | (l >> 19 & 15U) << 3 | (l >> 4 & 0x1FFU) << 7;
    GPIO_BOP(GPIOE) = e | (~e & PE_BUS) << 16;
    GPIO_BOP(GPIOD) = d | (~d & PD_BUS) << 16;
}

void hw_data_out(int on) {  // or inputs with the pull that hw_put's level chose: up in every read
    gpio_config(GPIOD, PD_DATA, on ? GPIO_OUT_PP | GPIO_2MHZ : GPIO_IN_PULLUP);
    gpio_config(GPIOE, PE_DATA, on ? GPIO_OUT_PP | GPIO_2MHZ : GPIO_IN_PULLUP);
}

uint16_t hw_get(void) {
    uint32_t d = GPIO_ISTAT(GPIOD), e = GPIO_ISTAT(GPIOE);
    return (uint16_t)((d >> 14 & 3U) | (d & 3U) << 2 | (e >> 7 & 0x1FFU) << 4 | (d >> 8 & 7U) << 13);
}

uint32_t hw_now(void) { return DWT->CYCCNT; }
void hw_feed(void) { board_watchdog_feed(); }

void hw_quiet(int on) {
    if (on) __disable_irq();
    else __enable_irq();
}

static void lines_by_hand(void) {
    hw_put(0x07FFFFFFU);
    gpio_config(GPIOD, PD_BUS & ~PD_DATA, GPIO_OUT_PP | GPIO_2MHZ);
    gpio_config(GPIOE, PE_BUS & ~PE_DATA, GPIO_OUT_PP | GPIO_2MHZ);
    hw_data_out(0);
}

void hw_burst(int write, uint32_t n) {
    fpga_bus_init();
    for (uint32_t i = 0; i < n; i++) {
        if (write) fpga_write(6U, 0x5AA5U);
        else (void)fpga_read(6U);
    }
    __DSB();
    lines_by_hand();
}

static bool clock_ok(void) {
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    return rcu_ck_sys() == PM_HZ;
}

#define HOLD_US 10000U  // the first round's codes; each round doubles it
#define ROUNDS 6U       // 1.9 s in all

static size_t map(void *dst, size_t cap) {
    if (cap < sizeof(pm_result_t) || !clock_ok()) return 0;
    __DSB();
    lines_by_hand();
    pm_run(dst, HOLD_US, ROUNDS);
    fpga_bus_init();
    return sizeof(pm_result_t);
}

// --- the module ---

SLOW static const char *unfit(void) {
    struct model m;
    model_parse(CAL_REC, &m);
    return m.known ? NULL : "Not for this model";  // another board's FPGA is wired differently (docs/models.md)
}

SLOW static const char *blocked(void) {
    const char *why = unfit();
    if (why) return why;
    if (gen_is_on()) return "Switch the generator off first";
    return power_ok() ? NULL : "Battery low: connect USB";
}

static const struct gw_hw hw = {running, power_ok, map, blocked};

// --- the automatic install's view of the scope (gwauto.h) ---

SLOW static bool calm(void) {
    return !res_replying() && !autoset_active() && !selfcal_active() && !shots_busy() && !waves_busy() && !scrpng_active() &&
           !power_ui_shown() && !gateware_ui_shown();
}

// Nobody on the bus. Our ID alone, without READY, is somebody: an image still starting, or for another map
SLOW static bool dark(void) {
    if (running() != GW_NONE) return false;
    return fpga_read(SCOPE_HW_ID0) != SCOPE_HW_ID0_IS && fpga_read(SCOPE_HW_ID1) != SCOPE_HW_ID1_IS;
}

// At once (owner, 2026-12-21: no idle wait), but not through a save or a meter log; the settings are saved on the way out
SLOW static bool may_reload(void) { return calm() && !logs_app_meter_log() && !shots_active() && !waves_active(); }

SLOW static uint32_t build(void) { return fpga_read(FH_BUILD) | (uint32_t)fpga_read(FH_BUILD + 1U) << 16; }

SLOW static void notice(const char *text, bool last) {
    if (last) modes_toast(text, board_millis());
    else modes_toast_behind(text, board_millis());  // "Battery low" and the like stay readable
    if (last) gateware_ui_tell(text);
    if (last) log_printf("FPGA image: %s", text);
}

static const struct gwa_hw auto_hw = {unfit, blocked, calm, may_reload, running, dark, build, notice};

SLOW void gateware_init(bool power_on) {
    ff_init(&spi1_hw_bus, spi1_hw_hold);
    gwi_init(blocked, GWI_STOCK_CRC);
    gateware_scpi_register(&hw);
    gwauto_init(&auto_hw, power_on);
    log_printf(GWI_MAP_TEXT);  // oscupdate.py finds it in app.bin, to check an FPGA image against
}

void gateware_poll(void) {
    static bool was;
    gws_poll(board_millis());
    ff_poll();
    gwi_poll();
    gwauto_poll(board_millis());
    if (was && !gwi_active()) {
        struct gwi_status st;
        gwi_status(&st);
        log_printf("FPGA install: %s", st.msg);
    }
    was = gwi_active();
}

bool gateware_busy(void) {
    struct ff_status st;
    ff_status(&st);
    return st.state == FF_BUSY || gwi_active() || gws_active();
}

bool gateware_reload_due(void) {
    if (reload_from < 0) reload_from = gateware_take_reload();
    return reload_from >= 0;
}

SLOW void gateware_reload(void) {
    if (reload_from < 0) return;
    if (running() == GW_FREEHDS) {
        fpga_write(FH_REBOOT_ADDR, (uint16_t)reload_from);
        fpga_write(FH_REBOOT_KEY, 0xB007U);
    } else if (clock_ok()) {  // the mapping gateware: it must learn the lines first
        lines_by_hand();
        pm_reload((uint32_t)reload_from, HOLD_US, ROUNDS);
        fpga_bus_init();
    }
    reload_from = -1;
}
