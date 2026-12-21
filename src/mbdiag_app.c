#include "mbdiag.h"
#include "dataflash.h"
#include "deepread.h"
#include "dlog_app.h"
#include "scope.h"

static uint32_t baud, config;
static uint32_t settings(void) {
    struct uart_fmt f;
    decode_uart_format(&f);
    return f.bits | f.stop << 4 | f.parity << 8 | decode_source() << 12 | decode_rx() << 16 | decode_modbus_inv() << 17;
}
bool mb_active(void) {
    return mb.state == MB_RUN || mb.state == MB_WAIT;
}
void mb_set(enum mb_state s) {
    mb_tick(df_now_us(), s == MB_RUN);
    mb.state = s;
    deep_set_fresh(dlog_app_on() || mb_active());
}
bool mb_start(void) {
    if (decode_proto() != DECODE_MODBUS) return false;
    baud = decode_baud();
    config = settings();
    mb_reset();
    mb_set(MB_WAIT);
    if (mb_visible) mb_home();
    return true;
}
void mb_poll(bool scope) {
    if (!scope) mb_visible = false;
    if (!mb_active() && mb.state != MB_HOLD) return;
    if (decode_proto() != DECODE_MODBUS || settings() != config || baud != decode_baud()) {
        mb_set(MB_CONFIG);
        return;
    }
    if (mb.state == MB_HOLD) return;
    struct scope_info si;
    scope_info(&si);
    bool running = scope && si.running && si.state != SCOPE_STOP;
    mb.state = running ? MB_RUN : MB_WAIT;
    mb_tick(df_now_us(), running);
}
