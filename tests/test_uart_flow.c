// The XOFF/XON pause of the scope's USART0 transmitter (src/uart_flow.c): states, the longest pause, the timeout.
#include <stdio.h>

#include "uart_flow.h"
#include "uart_rx.h"

static int fails;
#define CHECK(c)                                              \
    do {                                                      \
        if (!(c)) {                                           \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                          \
        }                                                     \
    } while (0)

static struct uart_flow f;
static struct uart_stats st;

static void reset(void) {
    f = (struct uart_flow){0};
    st = (struct uart_stats){0};
}

static void test_pause_and_resume(void) {
    reset();
    uart_flow_tick(&f, &st, 5000);
    uart_flow_ctl(&f, &st, UART_XON);  // XON while running: nothing
    CHECK(!f.paused && !uart_flow_take_resume(&f) && st.pauses == 0);
    uart_flow_ctl(&f, &st, UART_XOFF);
    CHECK(f.paused && st.pauses == 1);
    uart_flow_tick(&f, &st, 5120);
    uart_flow_ctl(&f, &st, UART_XOFF);  // repeated XOFF: one pause
    CHECK(f.paused && st.pauses == 1);
    uart_flow_tick(&f, &st, 5300);
    uart_flow_ctl(&f, &st, UART_XON);
    CHECK(!f.paused && st.pauses == 1 && st.pause_ms_max == 300 && st.pause_timeouts == 0);
    CHECK(uart_flow_take_resume(&f) && !uart_flow_take_resume(&f));
    uart_flow_tick(&f, &st, 9000);  // a shorter one does not lower the longest
    uart_flow_ctl(&f, &st, UART_XOFF);
    uart_flow_tick(&f, &st, 9050);
    uart_flow_ctl(&f, &st, UART_XON);
    CHECK(st.pauses == 2 && st.pause_ms_max == 300);
}

static void test_timeout(void) {
    reset();
    uart_flow_tick(&f, &st, 100);
    uart_flow_ctl(&f, &st, UART_XOFF);
    uart_flow_tick(&f, &st, 100 + UART_FLOW_TIMEOUT_MS - 1U);
    CHECK(f.paused);
    uart_flow_tick(&f, &st, 100 + UART_FLOW_TIMEOUT_MS);
    CHECK(!f.paused && st.pause_timeouts == 1 && st.pause_ms_max == UART_FLOW_TIMEOUT_MS && uart_flow_take_resume(&f));
    // refreshed XOFFs keep a long pause alive, and a late XON ends it normally
    reset();
    uart_flow_tick(&f, &st, 0);
    uart_flow_ctl(&f, &st, UART_XOFF);
    for (uint32_t t = 250; t <= 5000; t += 250) {
        uart_flow_tick(&f, &st, t);
        CHECK(f.paused);
        uart_flow_ctl(&f, &st, UART_XOFF);
    }
    uart_flow_tick(&f, &st, 5100);
    uart_flow_ctl(&f, &st, UART_XON);
    CHECK(!f.paused && st.pauses == 1 && st.pause_timeouts == 0 && st.pause_ms_max == 5100);
    // the clock wrapping round does not end a pause early or hold one for ever
    reset();
    uart_flow_tick(&f, &st, 0xFFFFFF00U);
    uart_flow_ctl(&f, &st, UART_XOFF);
    uart_flow_tick(&f, &st, 0xFFFFFF00U + 600U);  // wrapped to 0x158
    CHECK(f.paused);
    uart_flow_tick(&f, &st, 0xFFFFFF00U + 1000U);
    CHECK(!f.paused && st.pause_timeouts == 1 && st.pause_ms_max == 1000);
}

int main(void) {
    test_pause_and_resume();
    test_timeout();
    printf("%s\n", fails ? "uart_flow: FAILED" : "uart_flow: OK");
    return fails != 0;
}
