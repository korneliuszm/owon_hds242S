// An I2C bus played on the leads of an RP2040-Zero debug probe, for the scope's I2C trigger: README.md.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <stdio.h>

#include "bus.pio.h"
#include "command.h"
#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/watchdog.h"
#include "pico/stdio_usb.h"
#include "pico/stdlib.h"
#include "pins.h"

#define STR(x) STR_(x)
#define STR_(x) #x
#define BUS_MASK (1U << SRC_PIN_SCL | 1U << SRC_PIN_SDA)
_Static_assert(SRC_PIN_SDA == SRC_PIN_SCL + 1, "bus.pio writes both pins at once");
// The probe's UART (8, 9), its unused direction line (11) and the target's reset (14)
_Static_assert(!((BUS_MASK | 1U << SRC_PIN_LED) & (1U << 8 | 1U << 9 | 1U << 11 | 1U << 14)), "a pin that is never driven");
_Static_assert(PAT_CLK_HZ % 1000U == 0, "whole kHz");

static struct source source;
static bool driving, leaving;
static unsigned dma, sm, sm_led, at_push_pull, at_open_drain;
static PIO const bus = pio0, led = pio1;

// Both pins inputs, pulled up so that the lines rest high
static void release(void) {
    dma_channel_abort(dma);
    pio_sm_set_enabled(bus, sm, false);
    for (unsigned pin = SRC_PIN_SCL; pin <= SRC_PIN_SDA; pin++) {
        gpio_init(pin);
        gpio_pull_up(pin);
    }
    driving = false;
}

static void send(const struct source *s) { dma_channel_transfer_from_buffer_now(dma, s->word, s->words); }

static void start(struct source *s) {
    bool od = s->cfg.open_drain;
    unsigned at = od ? at_open_drain : at_push_pull;
    pio_sm_config c = od ? bus_open_drain_program_get_default_config(at) : bus_push_pull_program_get_default_config(at);
    sm_config_set_out_pins(&c, SRC_PIN_SCL, 2);
    sm_config_set_out_shift(&c, true, true, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    pio_sm_init(bus, sm, at, &c);
    // Both lines high before the pins are the PIO's
    pio_sm_set_pins_with_mask(bus, sm, od ? 0 : BUS_MASK, BUS_MASK);
    pio_sm_set_pindirs_with_mask(bus, sm, od ? 0 : BUS_MASK, BUS_MASK);
    for (unsigned pin = SRC_PIN_SCL; pin <= SRC_PIN_SDA; pin++) pio_gpio_init(bus, pin);
    driving = true;
    pio_sm_set_enabled(bus, sm, true);
    send(s);
}

// The state machine waits for a word and none will come: the flag comes back at once only while it does
static bool sent(void) {
    if (dma_channel_is_busy(dma)) return false;
    uint32_t stall = 1U << (PIO_FDEBUG_TXSTALL_LSB + sm);
    bus->fdebug = stall;
    busy_wait_at_least_cycles(8);
    return bus->fdebug & stall;
}

static unsigned lines(void) { return (gpio_get(SRC_PIN_SCL) ? 1U : 0U) | (gpio_get(SRC_PIN_SDA) ? 2U : 0U); }
static void leave(void) { leaving = true; }

static const struct src_hw hw = {
    .pins = "SCL=GP" STR(SRC_PIN_SCL) " SDA=GP" STR(SRC_PIN_SDA), .start = start, .lines = lines, .leave = leave};

static void led_init(void) {
    unsigned at = (unsigned)pio_add_program(led, &led_program);
    pio_sm_config c = led_program_get_default_config(at);
    sm_config_set_sideset_pins(&c, SRC_PIN_LED);
    sm_config_set_out_shift(&c, false, true, 24);
    sm_config_set_clkdiv_int_frac(&c, PAT_CLK_HZ / 8000000U, (PAT_CLK_HZ % 8000000U) / 31250U);
    pio_gpio_init(led, SRC_PIN_LED);
    pio_sm_set_consecutive_pindirs(led, sm_led, SRC_PIN_LED, 1, true);
    pio_sm_init(led, sm_led, at, &c);
    pio_sm_set_enabled(led, sm_led, true);
}

// Blue while the pins are inputs, green while they are driven
static void led_show(void) {
    static int shown = -1;
    if (shown == driving) return;
    shown = driving;
    pio_sm_put_blocking(led, sm_led, (driving ? 0x100000U : 0x000010U) << 8);  // green, red, blue
}

static void read_line(void) {
    static char line[SRC_LINE], reply[SRC_REPLY];
    static size_t n;
    int c = getchar_timeout_us(0);
    if (c < 0 || c == '\r') return;
    if (c != '\n') {
        if (n < sizeof line) line[n++] = (char)c;  // full: too long, and told so at its end
        return;
    }
    if (n == sizeof line) {
        puts("error too long");
    } else if (n) {
        line[n] = 0;
        src_command(&source, &hw, line, reply, sizeof reply);
        puts(reply);
    }
    n = 0;
}

int main(void) {
    dma = (unsigned)dma_claim_unused_channel(true);
    sm = (unsigned)pio_claim_unused_sm(bus, true);
    sm_led = (unsigned)pio_claim_unused_sm(led, true);
    release();
    set_sys_clock_khz(PAT_CLK_HZ / 1000U, true);
    at_push_pull = (unsigned)pio_add_program(bus, &bus_push_pull_program);
    at_open_drain = (unsigned)pio_add_program(bus, &bus_open_drain_program);
    dma_channel_config d = dma_channel_get_default_config(dma);
    channel_config_set_dreq(&d, pio_get_dreq(bus, sm, true));
    dma_channel_configure(dma, &d, &bus->txf[sm], NULL, 0, false);
    src_init(&source);
    led_init();
    stdio_init_all();
    for (;;) {
        led_show();
        if (driving && !stdio_usb_connected()) {  // unplugged, asleep, or the port closed
            release();
            src_dropped(&source);
        }
        if (driving && sent()) {
            if (src_sent(&source)) send(&source);
            else release();
        }
        read_line();
        if (leaving) {
            stdio_flush();
            sleep_ms(50);
            watchdog_reboot(0, 0, 0);  // the flash's firmware starts: this one was only in RAM
            for (;;) tight_loop_contents();
        }
    }
}
