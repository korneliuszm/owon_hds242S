// The USART0 link rate (src/uart_baud.c): the fixed rate's real error on both bus clocks, and the counters' query.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scpi.h"
#include "uart_baud.h"

static int fails;
#define CHECK(c)                                              \
    do {                                                      \
        if (!(c)) {                                           \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                          \
        }                                                     \
    } while (0)

// The rate the register gives at the bus clock, in 1/1e6 of the wanted one
static long error_ppm(uint32_t clk, uint32_t baud) {
    uint32_t div = ub_div(clk, baud);
    double real = (double)clk / div;  // USARTDIV = div / 16, baud = clk / (16 x USARTDIV)
    return (long)((real - baud) / baud * 1e6);
}

static void test_register_error(void) {
    // PCLK2 (USART0) is 120 MHz on this unit (bring-up notes: BAUD 0x412 = 1042 at 115200), PCLK1 (USART1) 60 MHz
    static const uint32_t rates[] = {115200, 230400, 460800, 921600, 1500000, 2000000};
    for (int c = 0; c < 2; c++) {
        uint32_t clk = c ? 60000000U : 120000000U;
        for (int i = 0; i < (int)(sizeof rates / sizeof rates[0]); i++) {
            long ppm = error_ppm(clk, rates[i]);
            if (getenv("UB_PRINT")) printf("PCLK %u Hz, %u baud: BAUD=0x%X, error %+.3f %%\n", clk, rates[i], ub_div(clk, rates[i]), ppm / 1e4);
            CHECK(ppm > -2000 && ppm < 2000);  // 0.2 %: a receiver tolerates about 3 % over a frame
        }
    }
    CHECK(UART_LINK_BAUD == 1500000U);
    CHECK(ub_div(120000000U, 115200U) == 0x412U);  // what stock and the bring-up notes use
    CHECK(ub_div(120000000U, 460800U) == 0x104U);         // the link until 2026-12-03
    CHECK(ub_div(120000000U, UART_LINK_BAUD) == 0x50U);  // INTDIV 5, FRADIV 0: exact
}

static bool line(const struct uart_stats *u, const char *s, char *reply) {
    char tmp[128];
    strncpy(tmp, s, sizeof tmp - 1);
    tmp[sizeof tmp - 1] = 0;
    reply[0] = 0;
    return ub_line(u, tmp, strlen(tmp), reply, 128);
}

static void test_query(void) {
    struct uart_stats u = {0};
    char r[128];
    CHECK(line(&u, ":SYSTem:UART:BAUD?", r) && !strcmp(r, "1500000,0,0,0,0,0,0"));
    ub_add(&u, 10, false, false);
    ub_add(&u, 1, true, false);
    ub_add(&u, 1, false, true);
    ub_add(&u, 1, true, true);
    CHECK(line(&u, "syst:uart:baud?", r) && !strcmp(r, "1500000,13,2,2,0,0,0"));
    CHECK(line(&u, "  :SYSTem:UART:BAUD?   ", r));
    // not ours: other nodes, the set form, parameters, other commands
    CHECK(!line(&u, ":SYSTem:UART:BAUD 460800", r));
    CHECK(!line(&u, ":SYSTem:UART:BAUD? 115200", r));
    CHECK(!line(&u, ":SYSTem:UART:PARity?", r));
    CHECK(!line(&u, ":SYSTem:UART?", r));
    CHECK(!line(&u, ":SYSTem:BAUD?", r));
    CHECK(!line(&u, ":SYSTem:UART:BAUDrate?", r));
    CHECK(!line(&u, "*IDN?", r));
    CHECK(!line(&u, "", r));
}

int main(void) {
    scpi_init("SER", "0.5");
    test_register_error();
    test_query();
    printf("%s\n", fails ? "uart_baud: FAILED" : "uart_baud: OK");
    return fails != 0;
}
