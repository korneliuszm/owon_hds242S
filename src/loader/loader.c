// The resident loader, linked once for each slot (docs/loader-and-updates.md): started by stage 0, it starts
// the main image when it is committed and intact, else stays, shows why, and takes a new one over USB or USART0
// (the BLE bridge). It can't write its own pages or the other slot.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "board.h"
#include "boardmap.h"
#include "fpga.h"
#include "handoff.h"
#include "hw.h"
#include "keys.h"
#include "layout.h"
#include "lcd.h"
#include "scpi.h"
#include "ui/gfx.h"
#include "ui/loader_screen.h"
#include "uart_baud.h"
#include "uart_dma.h"
#include "update.h"
#include "usb.h"

#define STR_(x) #x
#define STR(x) STR_(x)
#if LOADER_SLOT == 0
#define SLOT_LETTER "A"
#else
#define SLOT_LETTER "B"
#endif
#define VERSION "loader V" STR(LOADER_VERSION) " slot " SLOT_LETTER  // *IDN?'s last field and the screen's corner
#define FROM_ME (LOADER_SLOT == 0 ? MAILBOX_FROM_A : MAILBOX_FROM_B)  // to the main image: never rewrite my slot (C9)
#define DRAW_EVERY_MS 150U   // the screen follows an update at most this often
#define UART_GAP_MS 10U      // no screen work while bytes arrive on USART0: a line is 15 ms of them
#define STAY_KEY KEY_F1      // held at power-on: stay in the loader
#define KEY_WAIT_MS 50U      // the key scan takes 20 ms a round
#define POWER_OFF_MS 1000U   // power key held this long: off (as the main image)

// Read by stage 0's slot check (slots.c), by the main image's slot writer and by the tools
const struct loader_tag loader_tag __attribute__((section(".loader_tag"), used)) = {LOADER_TAG_MAGIC, LOADER_VERSION};

const uint8_t *update_flash(uint32_t addr) { return (const uint8_t *)(uintptr_t)addr; }
bool update_vectors_ok(uint32_t base, uint32_t limit) { return handoff_vectors_ok(base, limit); }
void update_feed(void) { board_watchdog_feed(); }

// --- USART0: the internal header, where the BLE bridge sits (8N1 at UART_LINK_BAUD, replies only, "\r\n" as stock) ----

static struct line_rx uart;
static volatile uint32_t uart_rx_ms;  // when a byte last arrived (the pass that took it from the DMA ring)
static char uart_reply[128];

// What the DMA stored in its ring (uart_dma.c) is taken here by polling: no interrupt per byte
static void uart_sink(char c, bool error) { line_rx_byte(&uart, c, error); }

static void uart_drain(void) {
    if (uart_dma_poll(uart_sink)) uart_rx_ms = board_millis();
}

static void uart_init(void) {  // as the main image's log_init: USART first, so TX idles high on the pin
    RCU_APB2EN |= RCU_APB2_PA;
    RCU_APB2EN |= RCU_APB2_USART0;
    usart_init(USART0, UART_LINK_BAUD);
    gpio_config(GPIOA, GPIO_PIN_9, GPIO_AF_PP | GPIO_50MHZ);
    gpio_config(GPIOA, GPIO_PIN_10, GPIO_IN_FLOATING);
    uart_dma_start();  // no USART0 interrupt in the loader: its replies are sent polled
}

static void uart_put(char c) {
    while (!(USART_STAT0(USART0) & USART_STAT0_TBE)) {
    }
    USART_DATA(USART0) = (uint8_t)c;
}

// Waiting lines: run each, send its reply (polled, at most ~11 ms). Lines come back to back only inside an
// update window, whose lines have no reply; the host sends nothing during a reply or a flash write.
static void uart_poll(void) {
    uart_drain();
    if (uart.lost) {
        uart.lost = 0;
        scpi_error_push(SCPI_ERR_INPUT_OVERRUN);
    }
    char *line;
    while ((line = (char *)line_rx_peek(&uart)) != NULL) {  // executed in place: the slot is ours until released
        size_t len = strlen(line);
        scpi_out_t out = {.buf = uart_reply, .cap = sizeof uart_reply};
        if (ub_line(uart_dma_stats(), line, len, uart_reply, sizeof uart_reply)) {
            for (const char *s = uart_reply; *s; s++) uart_put(*s);
            uart_put('\r');
            uart_put('\n');
        } else if (scpi_execute(line, len, &out)) {
            size_t n = out.overflow ? 0 : out.len;
            if (n && out.buf[n - 1] == '\n') n--;
            for (size_t i = 0; i < n; i++) uart_put(out.buf[i]);
            if (out.overflow) {
                for (const char *s = "error"; *s; s++) uart_put(*s);
            }
            uart_put('\r');
            uart_put('\n');
        }
        line_rx_release(&uart);
        board_watchdog_feed();
        uart_drain();  // the next line of a window arrives while this one runs
    }
}

// --- the screen: only where the loader stays; drawn between updates' bytes, never during them -------------------

static bool ui_ok, image_ok;
static const char *stay_why = "";
static struct update_progress shown;
static bool drawn;
static uint32_t drawn_at;

static void display_init(void) {
    fpga_bus_init();
    if (!fpga_wait_ready(2000U)) return;  // no screen: the light still blinks and the update still works
    lcd_init();                           // backlight, FPGA layer off, the panel driver's setup
    uint16_t pal[14];
    memcpy(pal, gfx_palette, sizeof gfx_palette);
    pal[13] = GFX_PALETTE_CD;
    lcd_palette(pal, 14);
    gfx_init(lcd_frame());
    const char *unused;
    image_ok = update_image_ok(&unused);
    ui_ok = true;
}

static void draw(const struct update_progress *p, uint32_t now) {
    ui_loader_view_t v = {
        .state = (uint8_t)p->state,
        .version = VERSION,
        .why = stay_why,
        .can_start = !update_dry_run() && (p->state == UPDATE_DONE || (p->state == UPDATE_IDLE && image_ok)),
        .received = p->received,
        .length = p->length,
        .detail = p->reason,
    };
    ui_loader_screen(&v);
    lcd_flush();
    shown = *p;
    drawn = true;
    drawn_at = now;
}

static bool changed(const struct update_progress *p) {
    if (!drawn || p->state != shown.state) return true;
    if (p->state != UPDATE_RECEIVING) return false;
    return p->length && p->received * 1000U / p->length != shown.received * 1000U / p->length;
}

// Called every loop pass; draws when the state or the percentage moved, and nothing is arriving
static void ui_poll(uint32_t now) {
    if (!ui_ok || (drawn && now - drawn_at < DRAW_EVERY_MS)) return;
    if (uart.head != uart.tail || now - uart_rx_ms < UART_GAP_MS || usb_tx_busy()) return;
    struct update_progress p;
    update_progress(&p);
    if (changed(&p)) draw(&p, now);
}

// F1 (after it has been released) starts the image, when there is an intact one
static void start_poll(bool *armed) {
    bool f1 = keys_number(keys_code()) == STAY_KEY;
    if (!f1) *armed = true;
    struct update_progress p;
    update_progress(&p);
    bool can = !update_dry_run() && (p.state == UPDATE_DONE || (p.state == UPDATE_IDLE && image_ok));
    if (f1 && *armed && can && ui_ok) handoff_jump(boardmap()->app_base, FROM_ME);
}

int main(void) {
    board_power_hold();
    board_watchdog_feed();
    uint32_t mail = MAILBOX[0];
    bool dry = mail == MAILBOX_LOADER_DRY && MAILBOX[1] == ~mail;  // the migration image's rehearsal
    bool asked = (mail == MAILBOX_LOADER || mail == MAILBOX_LOADER_UART || dry) && MAILBOX[1] == ~mail;
    MAILBOX[0] = MAILBOX[1] = 0;
    keys_init();
    board_tick_start();
    for (uint32_t t0 = board_millis(); board_millis() - t0 < KEY_WAIT_MS;) board_watchdog_feed();
    bool key = keys_number(keys_code()) == STAY_KEY;

    const char *why = "";
    if (dry) why = "rehearsal: nothing is written";
    else if (asked) why = mail == MAILBOX_LOADER ? "asked over USB" : "asked over UART";
    else if (key) why = "key held at power-on";
    else if (update_image_ok(&why)) handoff_jump(boardmap()->app_base, FROM_ME);

    uart_init();  // soon: the bridge sleeps after 1 s of a low TX line
    board_run_led_init(false);
    scpi_init(usb_serial(), VERSION);
    update_register(why);
    update_set_dry_run(dry);
    usb_init();
    stay_why = why;
    display_init();
    bool armed = false;  // the key that switched the scope on may still be down
    bool f1_armed = false;
    uint32_t key_since = 0;
    for (;;) {
        board_watchdog_feed();
        usb_poll();
        uart_poll();
        uint32_t now = board_millis();
        update_poll(now);  // a stalled job fails after 30 s: the power key below works again (review C1)
        ui_poll(now);
        start_poll(&f1_armed);
        bool down = board_power_key();
        if (!down) armed = true;
        if (!down || !armed || update_receiving()) key_since = now;  // never off in the middle of an update
        else if (now - key_since >= POWER_OFF_MS) board_power_off();
        board_run_led((board_millis() / 250U) % 2U == 0);  // blinking: in the loader
        if (update_run_requested() && !usb_tx_busy()) {
            while (!(USART_STAT0(USART0) & USART_STAT0_TC)) {  // the last reply byte out of the shift register
            }
            handoff_jump(boardmap()->app_base, FROM_ME);
        }
    }
}
