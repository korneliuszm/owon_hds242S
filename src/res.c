#include "res.h"

#include "autoset.h"
#include "dataflash.h"
#include "debug_scpi.h"
#include "power_ui.h"
#include "refs.h"
#include "refs_app.h"
#include "scrpng.h"
#include "selfcal.h"
#include "dlog.h"
#include "mlog.h"
#include "shots.h"
#include "uart_scpi.h"
#include "usb.h"
#include "waves.h"

bool res_replying(void) { return usb_tx_busy() || uart_scpi_busy(); }

// One of the two links at a time owns the record buffer: a USART0 reply holds USB off (a screenshot over BLE takes
// 20 s), and a line from USART0 waits for the USB reply in progress; a save works in it, so no command meanwhile
bool res_usb_may_read(void) { return !uart_scpi_busy() && !shots_busy() && !waves_busy(); }
bool res_uart_may_read(void) { return !usb_tx_busy() && !shots_busy() && !waves_busy(); }

bool res_save_may_start(void) { return !res_replying() && !debug_screen_busy() && !selfcal_active() && !waves_busy(); }
bool res_readback_may_start(void) { return !shots_busy() && !waves_busy() && !scrpng_active(); }

// Bytes already in USART0's TX ring don't matter, only a reply still read out of the buffer (USB is checked by
// decode_scpi.c itself: it lends the buffer to that reply)
bool res_decode_may_run(void) {
    return !uart_scpi_replying() && !selfcal_active() && !shots_busy() && !waves_busy() && !scrpng_active();
}

// zoyi_scpi.c's record lease: both read records of their own, which a paused acquisition would leave stale
bool res_acq_may_hold(void) { return !selfcal_active() && !autoset_active(); }

bool res_record_may_read(void) {
    return !res_replying() && !selfcal_active() && !shots_busy() && !waves_busy() && !scrpng_active();
}
bool res_wave_may_read(void) { return !res_replying() && !selfcal_active() && !shots_busy() && !scrpng_active(); }

// A frame would gap the bytes the bridge waits for during a USART0 reply; a save and a read-back hold the frame; a shown
// reference is read from the data flash, which waits while an erase runs there
bool res_may_draw(void) {
    return !power_ui_shown() && !debug_screen_busy() && !uart_scpi_busy() && !shots_busy() && !(refs_app_mask() && df_busy());
}

// A flash write stalls the CPU (an erase up to 800 ms); Self calibration's temporary settings are never stored
bool res_flash_may_write(void) {
    return !res_replying() && !power_ui_shown() && !selfcal_active() && !shots_active() && !refs_active() && !waves_active() &&
           !mlog_active() && !dlog_active();
}
