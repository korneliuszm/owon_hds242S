#include "uart_flow.h"

#include "uart_rx.h"

static void end_pause(struct uart_flow *f, struct uart_stats *st) {
    uint32_t ms = f->now - f->began;
    if (ms > st->pause_ms_max) st->pause_ms_max = ms;
    f->paused = false;
    f->resumed = true;
}

void uart_flow_tick(struct uart_flow *f, struct uart_stats *st, uint32_t now_ms) {
    f->now = now_ms;
    if (f->paused && now_ms - f->last_xoff >= UART_FLOW_TIMEOUT_MS) {
        st->pause_timeouts++;
        end_pause(f, st);
    }
}

void uart_flow_ctl(struct uart_flow *f, struct uart_stats *st, uint8_t c) {
    if (c == UART_XOFF) {
        if (!f->paused) {
            st->pauses++;
            f->began = f->now;
            f->paused = true;
        }
        f->last_xoff = f->now;
    } else if (c == UART_XON && f->paused) {
        end_pause(f, st);
    }
}

bool uart_flow_take_resume(struct uart_flow *f) {
    bool r = f->resumed;
    f->resumed = false;
    return r;
}
