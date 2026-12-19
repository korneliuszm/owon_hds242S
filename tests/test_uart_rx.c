// The DMA receive ring's logic (src/uart_rx.c) on a fake DMA channel: the remaining-count register counting down and
// reloading, the transfer-complete flag set at each wrap and cleared by the poll, bytes written behind the CPU's back.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "line_rx.h"
#include "uart_rx.h"

static int fails;
#define CHECK(c)                                              \
    do {                                                      \
        if (!(c)) {                                           \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                          \
        }                                                     \
    } while (0)

#define SIZE 16U

static struct {
    uint8_t mem[SIZE];
    uint32_t pos;  // where the DMA writes next
    bool tc;       // the channel's transfer-complete flag
} dma;

static struct uart_rx rx;
static char got[4096];
static unsigned ngot;
static bool last_error;
static unsigned errors_seen;

static void sink(char c, bool error) {
    if (ngot < sizeof got) got[ngot++] = c;
    last_error = error;
    if (error) errors_seen++;
}

static void reset(void) {
    memset(&dma, 0, sizeof dma);
    uart_rx_init(&rx, dma.mem, SIZE);
    ngot = errors_seen = 0;
}

static void hw_write(const char *s, size_t n) {  // the USART receives, the DMA stores
    for (size_t i = 0; i < n; i++) {
        dma.mem[dma.pos] = (uint8_t)s[i];
        if (++dma.pos == SIZE) {
            dma.pos = 0;
            dma.tc = true;
        }
    }
}

// One pass as uart_dma_poll does it: count from the register (SIZE - pos, reloading), flag read and cleared
static uint32_t pass(bool bad, bool over) {
    uint32_t cnt = SIZE - dma.pos;
    bool tc = dma.tc;
    dma.tc = false;
    return uart_rx_poll(&rx, cnt, tc, bad, over, sink);
}

static void test_basic(void) {
    reset();
    CHECK(pass(false, false) == 0);
    hw_write("abc", 3);
    CHECK(pass(false, false) == 3 && !strncmp(got, "abc", 3) && rx.st.rx_n == 3);
    CHECK(pass(false, false) == 0);
    hw_write("de", 2);
    CHECK(pass(false, false) == 2 && !strncmp(got, "abcde", 5));
    CHECK(rx.st.over_n == 0 && rx.st.bad_n == 0);
}

static void test_wrap(void) {
    reset();
    hw_write("0123456789AB", 12);
    CHECK(pass(false, false) == 12);
    ngot = 0;
    hw_write("CDEFGHIJ", 8);  // 4 to the end, the flag, 4 from the start
    CHECK(dma.tc);
    CHECK(pass(false, false) == 8 && ngot == 8 && !strncmp(got, "CDEFGHIJ", 8));
    CHECK(rx.st.over_n == 0);
    // the ring ends exactly at the end: the count reloads to SIZE (head 0) and the flag is set
    ngot = 0;
    hw_write("KLMNOPQRSTUV", 12);
    CHECK(dma.pos == 0 && dma.tc);
    CHECK(pass(false, false) == 12 && !strncmp(got, "KLMNOPQRSTUV", 12) && rx.st.over_n == 0);
}

static void test_full_and_lap(void) {
    // A lap between two passes cannot be told from the count alone: the flag against the pointers gives it away
    reset();
    hw_write("0123", 4);
    pass(false, false);
    ngot = 0;
    hw_write("ABCDEFGHIJKLMNOPQRST", 20);  // 20 bytes into 16: the oldest 4 are gone
    pass(false, false);
    CHECK(rx.st.over_n == 1);  // counted; what is there is delivered (the line CRCs and line_rx's drop-whole cope)
    // exactly SIZE bytes: head back at the tail, the flag set: counted too
    reset();
    hw_write("0123", 4);
    pass(false, false);
    hw_write("ABCDEFGHIJKLMNOP", 16);
    CHECK(pass(false, false) == 0 && rx.st.over_n == 1);
    // the pass after it carries on from where the pointers are
    hw_write("xy", 2);
    CHECK(pass(false, false) == 2);
}

static void test_flags(void) {
    reset();
    hw_write("abcd", 4);
    // every byte of the pass carries it (the event's byte may be any of them, review P14); one event counted
    CHECK(pass(true, false) == 4 && last_error && errors_seen == 4 && rx.st.bad_n == 1);
    hw_write("ef", 2);
    pass(false, true);
    CHECK(!last_error && rx.st.over_n == 1);
    hw_write("g", 1);
    pass(true, true);
    CHECK(rx.st.bad_n == 2 && rx.st.over_n == 2);
    // the same flag seen again with no byte stored since is the same event; no byte is blamed
    uint32_t before = errors_seen;
    pass(true, false);
    CHECK(errors_seen == before && rx.st.bad_n == 2);
    // seen clear, then set with nothing to deliver: a new event whose byte went by earlier: a damaged CR carries it
    pass(false, false);
    pass(true, false);
    CHECK(errors_seen == before + 1 && last_error && rx.st.bad_n == 3);
    // a wrap seen without the flag (read across the wrap): counted, delivered
    reset();
    hw_write("0123456789AB", 12);
    pass(false, false);
    hw_write("CDEFGHIJ", 8);
    dma.tc = false;
    CHECK(pass(false, false) == 8 && rx.st.over_n == 1);
}

// Into a line receiver: a damaged byte at the end of a batch drops that line only
static struct line_rx lr;
static void to_lines(char c, bool error) { line_rx_byte(&lr, c, error); }

static void test_lines(void) {
    reset();
    memset(&lr, 0, sizeof lr);
    hw_write("*IDN?\n", 6);
    uart_rx_poll(&rx, SIZE - dma.pos, false, false, false, to_lines);
    CHECK(line_rx_peek(&lr) && !strcmp(line_rx_peek(&lr), "*IDN?"));
    line_rx_release(&lr);
    hw_write("BAD", 3);
    uart_rx_poll(&rx, SIZE - dma.pos, false, true, false, to_lines);  // the batch's last byte is damaged
    hw_write("\n*OPC\n", 6);
    uart_rx_poll(&rx, SIZE - dma.pos, dma.tc, false, false, to_lines);
    CHECK(lr.lost == 1);
    CHECK(line_rx_peek(&lr) && !strcmp(line_rx_peek(&lr), "*OPC"));
}

// A long random stream, polled at random: every byte arrives once, in order, nothing counted, as long as no pass
// finds more than SIZE - 1 bytes waiting
static unsigned seq;
static void check_sink(char c, bool error) {
    CHECK(c == (char)('a' + seq % 26) && !error);
    seq++;
}

static void test_stream(void) {
    reset();
    seq = 0;
    unsigned sent = 0;
    srand(7);
    for (int round = 0; round < 20000; round++) {
        size_t n = (size_t)(rand() % 12);
        char b[12];
        for (size_t i = 0; i < n; i++) b[i] = (char)('a' + (sent + i) % 26);
        hw_write(b, n);
        sent += (unsigned)n;
        uint32_t waiting = (dma.pos + SIZE - rx.tail) % SIZE;
        if (waiting >= 4 || rand() % 3 == 0) {  // at most 3 left over plus 11 written: never a lap
            uint32_t cnt = SIZE - dma.pos;
            bool tc = dma.tc;
            dma.tc = false;
            uart_rx_poll(&rx, cnt, tc, false, false, check_sink);
        }
    }
    uint32_t cnt = SIZE - dma.pos;
    uart_rx_poll(&rx, cnt, dma.tc, false, false, check_sink);
    CHECK(seq == sent && rx.st.rx_n == sent);
    CHECK(rx.st.over_n == 0);
}


// The USART's sticky flags and the DMA's reads of DATA, as the manual describes them (p. 457): a set flag is cleared by a
// STAT0 read that saw it followed by a DATA read. The DMA reads DATA as each byte lands; our STAT0 read comes in the pass.
static struct {
    bool ferr, armed;
} usart;

static void hw_byte(char c, bool framing_error) {
    if (framing_error) usart.ferr = true;  // set as the byte is received ...
    hw_write(&c, 1);                       // ... and the DMA reads DATA at once
    if (usart.armed) usart.ferr = false, usart.armed = false;
}

static bool read_stat0(void) {
    if (usart.ferr) usart.armed = true;
    return usart.ferr;
}

// One pass as uart_dma_poll does it: STAT0 first, then the count
static uint32_t pass_usart(void) {
    bool bad = read_stat0();
    return pass(bad, false);
}

static void test_sticky_flag(void) {
    memset(&usart, 0, sizeof usart);
    reset();
    for (int i = 0; i < 5; i++) pass_usart();
    hw_byte('a', false);
    pass_usart();
    CHECK(rx.st.bad_n == 0);
    // one damaged byte, then 1000 passes of an idle line: one event (it was 1000 before the fix)
    hw_byte('b', true);
    pass_usart();
    CHECK(rx.st.bad_n == 1);
    for (int i = 0; i < 1000; i++) pass_usart();
    CHECK(rx.st.bad_n == 1);
    // the next good byte completes the clear; a later damaged byte is a second event
    hw_byte('c', false);
    pass_usart();
    CHECK(rx.st.bad_n == 1 && !usart.ferr);
    hw_byte('d', true);
    pass_usart();
    pass_usart();
    CHECK(rx.st.bad_n == 2);
    // a damaged byte followed by good ones before the pass: the flag stays until the pass has read it, one event
    memset(&usart, 0, sizeof usart);
    reset();
    hw_byte('x', true);
    hw_byte('y', false);
    hw_byte('z', false);
    pass_usart();
    CHECK(rx.st.bad_n == 1 && usart.ferr);  // the DMA's reads came before our STAT0 read
    pass_usart();
    CHECK(rx.st.bad_n == 1);
    hw_byte('w', false);
    pass_usart();
    CHECK(rx.st.bad_n == 1 && !usart.ferr);
    // damage seen during steady traffic: one event per damaged stretch, never one per pass
    memset(&usart, 0, sizeof usart);
    reset();
    int events = 0;
    for (int i = 0; i < 200; i++) {
        bool bad = i % 40 == 17;
        events += bad;
        hw_byte('a', bad);
        hw_byte('b', false);
        pass_usart();
        pass_usart();
    }
    CHECK(rx.st.bad_n == (uint32_t)events);
}

// XON and XOFF go to the flow handler, never to the sink, wherever they fall in the stream
static unsigned ctl_on, ctl_off;
static void ctl(uint8_t c, struct uart_stats *st) {
    (void)st;
    if (c == UART_XON) ctl_on++;
    if (c == UART_XOFF) ctl_off++;
}

static void test_flow_bytes(void) {
    reset();
    rx.ctl = ctl;
    ctl_on = ctl_off = 0;
    hw_write("ab\x13" "cd\x11" "e", 7);
    CHECK(pass(false, false) == 7);
    CHECK(ngot == 5 && !strncmp(got, "abcde", 5) && ctl_on == 1 && ctl_off == 1);
    // into the line receiver: a command split by flow bytes is one line
    memset(&lr, 0, sizeof lr);
    hw_write("*I\x13" "DN\x11" "?\n", 8);
    uart_rx_poll(&rx, SIZE - dma.pos, dma.tc, false, false, to_lines);
    CHECK(line_rx_peek(&lr) && !strcmp(line_rx_peek(&lr), "*IDN?"));
    // no handler (the loader): dropped all the same
    reset();
    hw_write("\x13" "a\x11", 3);
    CHECK(pass(false, false) == 3 && ngot == 1 && got[0] == 'a');
    // a flow byte with a framing error is noise: not a flow event, and its line is dropped
    reset();
    rx.ctl = ctl;
    ctl_on = ctl_off = 0;
    memset(&lr, 0, sizeof lr);
    hw_write("PUT\x13", 4);
    uart_rx_poll(&rx, SIZE - dma.pos, false, true, false, to_lines);
    hw_write("\n", 1);
    uart_rx_poll(&rx, SIZE - dma.pos, false, false, false, to_lines);
    CHECK(ctl_off == 0 && lr.lost == 1 && !line_rx_peek(&lr));
}

// A lap loses the bytes between the two passes: the line under way and the line the next bytes continue are both damaged and
// are dropped whole, not joined (review C10)
static void test_lap_drops_the_joined_line(void) {
    reset();
    memset(&lr, 0, sizeof lr);
    hw_write("AB", 2);  // the head of a line, no newline yet
    uart_rx_poll(&rx, SIZE - dma.pos, dma.tc, false, false, to_lines);
    dma.tc = false;
    hw_write("CD\nEFGH\nIJKLMNO\nQRS\n", 20);  // 20 into 16: only its last 4 bytes, the tail of a line, are still there
    uart_rx_poll(&rx, SIZE - dma.pos, dma.tc, false, false, to_lines);
    dma.tc = false;
    CHECK(rx.st.over_n == 1);
    CHECK(lr.lost == 1 && !line_rx_peek(&lr));  // "ABQRS" is not a command
    hw_write("*IDN?\n", 6);  // the next line is whole again
    uart_rx_poll(&rx, SIZE - dma.pos, dma.tc, false, false, to_lines);
    CHECK(line_rx_peek(&lr) && !strcmp(line_rx_peek(&lr), "*IDN?"));
    // exactly SIZE bytes, head back at the tail: nothing delivered, the line under way is still damaged
    reset();
    memset(&lr, 0, sizeof lr);
    hw_write("AB", 2);
    uart_rx_poll(&rx, SIZE - dma.pos, dma.tc, false, false, to_lines);
    dma.tc = false;
    hw_write("CDEFGHIJKLMNOPQR", 16);
    uart_rx_poll(&rx, SIZE - dma.pos, dma.tc, false, false, to_lines);
    dma.tc = false;
    hw_write("S\n", 2);
    uart_rx_poll(&rx, SIZE - dma.pos, dma.tc, false, false, to_lines);
    CHECK(lr.lost == 1 && !line_rx_peek(&lr));
}

// The line queue full (the main image, 2026-12-03): a '\n' and what follows stay in the ring, a wrap behind them is not a lap,
// and a real lap after a hold is still seen.
static bool room_ok;
static bool room(void) { return room_ok; }

static void test_hold_back(void) {
    reset();
    rx.room = room;
    room_ok = false;
    hw_write("ab\ncd\n", 6);
    CHECK(pass(false, false) == 2 && ngot == 2 && !memcmp(got, "ab", 2));  // stops before the '\n'
    CHECK(pass(false, false) == 0);                                        // still full: nothing taken, nothing lost
    room_ok = true;
    CHECK(pass(false, false) == 4 && ngot == 6 && !memcmp(got, "ab\ncd\n", 6) && rx.st.over_n == 0);
    // held across a wrap: the DMA wraps (flag cleared by that pass) while bytes wait before the end
    reset();
    rx.room = room;
    room_ok = true;
    hw_write("0123456789", 10);
    pass(false, false);
    room_ok = false;
    ngot = 0;
    hw_write("xy\nAB\nCD", 8);  // tail at 10, the DMA at 2: wrapped
    CHECK(pass(false, false) == 2 && rx.st.over_n == 0);
    CHECK(pass(false, false) == 0 && rx.st.over_n == 0);  // no new wrap, still behind the held bytes: no lap
    hw_write("E", 1);
    CHECK(pass(false, false) == 0 && rx.st.over_n == 0);
    room_ok = true;
    CHECK(pass(false, false) == 7 && ngot == 9 && !memcmp(got, "xy\nAB\nCDE", 9) && rx.st.over_n == 0);
    // held across a wrap, then the DMA wraps again past them: a lap, counted
    reset();
    rx.room = room;
    room_ok = true;
    hw_write("0123456789", 10);
    pass(false, false);
    room_ok = false;
    hw_write("xy\nAB\nCD", 8);
    pass(false, false);
    hw_write("0123456789abcdef", 16);
    room_ok = true;
    pass(false, false);
    CHECK(rx.st.over_n == 1);
}

int main(void) {
    test_hold_back();
    test_basic();
    test_lap_drops_the_joined_line();
    test_wrap();
    test_full_and_lap();
    test_flags();
    test_lines();
    test_stream();
    test_sticky_flag();
    test_flow_bytes();
    printf("%s\n", fails ? "uart_rx: FAILED" : "uart_rx: OK");
    return fails != 0;
}
