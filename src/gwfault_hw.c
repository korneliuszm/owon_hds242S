#include "gwfault_hw.h"

#include "autoset.h"
#include "board.h"
#include "fpga.h"
#include "fpga_bench.h"
#include "gen.h"
#include "gwfault.h"
#include "hot.h"
#include "lcd.h"
#include "meter.h"
#include "modes.h"
#include "powermgr.h"
#include "refs_app.h"
#include "scope.h"
#include "scope_hw.h"
#include "scope_ui.h"
#include "trigout.h"
#include "scpi.h"
#include "selfcal.h"
#include "zoyi_scpi.h"

#define R_STATUS 0x08U
#define R_UNLOCK 0x0CU
#define R_RESET_KEY 0x0EU  // gateware/rtl/fh_regs.vh
#define RESET_KEY 0xFA17U

static bool was_on;  // the generator's output when the fault came, until a recovery has said so

// First nothing more is written; then what borrowed settings gives them back, to the firmware's state alone. The output
// counts as off from here, given up or not; selfcal_cancel can't put it back on, as the group doesn't open
SLOW static void hw_down(void) {
    scope_down();
    was_on |= gen_lost();
    trigout_lost();
    autoset_cancel();
    selfcal_cancel();
    fpga_bench_end();
    zoyi_scpi_release();
}

// As main.c's boot: the panel (about 0.3 s), palette and light, U15's power and function line
SLOW static void screen_again(void) {
    lcd_init();
    modes_send_palette(modes_palette_cd());
    powermgr_light_again();
    refs_app_layer_forget();
    meter_gateware_again();
}

SLOW static void hw_restore(void) {
    screen_again();
    scope_restore();
    gen_recover();
    if (scope_fpga() != SCOPE_FPGA_OK) return;  // lost again meanwhile: the next recovery says it
    modes_toast(was_on ? "FPGA reset: output turned off" : "FPGA reset: set up again", board_millis());
    was_on = false;
}

SLOW static void hw_show(const char *text) {
    if (scope_hw_read_ours()) fpga_write(R_UNLOCK, 0);
    screen_again();
    modes_set(MODE_SCOPE, board_millis());  // the one screen with a message box for any text
    scope_ui_msg("FPGA fault", text, 0);
}

static const struct gwfault_ops hw = {scope_fpga, hw_down, hw_restore, hw_show};

void gwfault_hw_init(void) { gwfault_init(&hw); }

// RESet clears the gateware's registers as a lost PLL lock does, LOCK only locks it: either way its groups shut, and
// the recovery follows. Refused under any other gateware or map and while it isn't locked and unlocked as it should be;
// RESet also by an image that hasn't the key.
SLOW static int s_fault(const scpi_req_t *req) {
    static const char *const kinds[] = {"RESet", "LOCK", NULL};
    int k = scpi_param_choice(req->params, kinds);
    if (k < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    if (!fpga_bench_full_map() || fpga_read(R_STATUS) != 3U) return SCPI_ERR_EXEC;
    if (k == 0 && !(fpga_read(SCOPE_HW_FEATURES) & SCOPE_HW_F_RESET)) return SCPI_ERR_EXEC;
    if (k == 0) fpga_write(R_RESET_KEY, RESET_KEY);
    else fpga_write(R_UNLOCK, 0);
    return SCPI_OK;
}

// <ok|down|failed>,<recoveries since power-on>
SLOW static int q_fault(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    static const char *const names[] = {"ok,", "down,", "failed,"};
    struct gwfault_info i;
    gwfault_info(&i);
    scpi_out_str(out, names[i.phase]);
    scpi_out_int(out, (long)i.recovered);
    return SCPI_OK;
}

static const scpi_cmd_t cmds[] = {{":DEBug:GATEware:FAULt", s_fault, q_fault, NULL}};

void gwfault_scpi_register(void) { SCPI_REGISTER(cmds); }
