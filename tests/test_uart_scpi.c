// SCPI over USART0 (src/uart_scpi.c, with the real scpi.c, line_rx.c and log.c) on a fake UART: the byte
// feed, the line ring, replies through the TX ring (drained slowly, as the interrupt does), the base64 form of
// binary replies and of streamed ones, LOG? with its trailer, interleaved lines, a long line, key commands and
// the loader request.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "scpi.h"
#include "uart_baud.h"
#include "uart_flow.h"
#include "uart_rx.h"
#include "uart_scpi.h"

static int fails;
#define CHECK(c)                                              \
    do {                                                      \
        if (!(c)) {                                           \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                          \
        }                                                     \
    } while (0)

// --- fakes -------------------------------------------------------------------------------------------------

static uint32_t now_ms = 1000;
uint32_t board_millis(void) { return now_ms; }
static unsigned kicks;
void uart_scpi_kick(void) { kicks++; }
static struct uart_stats link_stats;  // what the DMA side would count
const struct uart_stats *uart_link_stats(void) { return &link_stats; }

// The test commands: text, small binary (in buf), large block (ext), length-prefixed, streamed, keys
static uint8_t big[5000];
static int last_key = -1;
static char key_name[16];

static int q_text(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, "hello 2k\xCE\xA9");  // UTF-8 stays text
    return SCPI_OK;
}

static int q_small(const scpi_req_t *req, scpi_out_t *out) {  // like :DEBug:STATus?: a block with zeros, in buf
    (void)req;
    uint8_t d[40];
    for (unsigned i = 0; i < sizeof d; i++) d[i] = (uint8_t)(i % 3 ? i : 0);
    scpi_out_block(out, d, sizeof d);
    return SCPI_OK;
}

static int q_big(const scpi_req_t *req, scpi_out_t *out) {  // like DISP:DATA?'s size class: ext
    (void)req;
    scpi_out_block(out, big, sizeof big);
    return SCPI_OK;
}

static int q_le32(const scpi_req_t *req, scpi_out_t *out) {  // stock-style, no '\n'
    (void)req;
    uint8_t h[4] = {0x58, 0x02, 0, 0};  // 600, little-endian: the raw reply of a screenshot piece, no '\n'
    scpi_out_bytes(out, h, 4);
    if (600 <= out->cap - out->len) {
        scpi_out_bytes(out, big, 600);
    } else {
        out->ext = big;
        out->ext_len = 600;
    }
    out->raw = true;
    return SCPI_OK;
}

#define PIECE 1000U
#define PIECES 4U
static uint8_t stream_buf[PIECE + 200U];
static unsigned piece, more_calls;
static size_t max_rest;
static uint8_t stream_all[PIECE * PIECES];

static size_t stream_more(const uint8_t *rest, size_t rest_n, const uint8_t **next) {
    more_calls++;
    if (rest_n > max_rest) max_rest = rest_n;
    if (!next || piece >= PIECES) return rest_n;
    if (rest_n) memmove(stream_buf, rest, rest_n);
    memcpy(stream_buf + rest_n, stream_all + piece * PIECE, PIECE);
    piece++;
    *next = stream_buf;
    return rest_n + PIECE;
}

static int q_stream(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    piece = 1;
    memcpy(stream_buf, stream_all, PIECE);
    scpi_out_str(out, "HDR");
    out->ext = stream_buf;
    out->ext_len = PIECE;
    out->more = stream_more;
    return SCPI_OK;
}

// What a decode or deep-read query asks (modes.c decode_allowed) when its line runs: the record buffer is free once the
// previous reply is out of it, though the TX ring may still hold its bytes
static int probes, probe_replying, probe_busy;
static int q_probe(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    probes++;
    probe_replying = uart_scpi_replying();
    probe_busy = uart_scpi_busy();
    scpi_out_str(out, "probed");
    return SCPI_OK;
}

static int s_key(const scpi_req_t *req) {
    strncpy(key_name, req->params, sizeof key_name - 1);
    last_key = 1;
    return SCPI_OK;
}

static int s_update(const scpi_req_t *req) {
    (void)req;
    return SCPI_OK;
}

static const scpi_cmd_t cmds[] = {
    {":TEST:TEXT", NULL, q_text, NULL},     {":TEST:SMALL", NULL, q_small, NULL},
    {":TEST:BIG", NULL, q_big, NULL},       {":TEST:LE32", NULL, q_le32, NULL},
    {":TEST:STREAM", NULL, q_stream, NULL}, {":KEY", s_key, NULL, NULL},
    {":TEST:PROBE", NULL, q_probe, NULL},
    {":SYSTem:KEY", s_key, NULL, NULL},     {":SYSTem:LOADer:UPDate", s_update, NULL, NULL},
};

// --- the link, as the interrupt and the main loop use it ------------------------------------------------------

static uint8_t outbuf[300000];
static size_t outn;

static void feed(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) uart_scpi_rx(s[i], false);
}
static void feed_str(const char *s) { feed(s, strlen(s)); }

// Poll and drain until nothing is left; the "interrupt" takes only per_pass bytes between polls (a slow link and a
// busy main loop), so the TX ring fills and the pump must wait for room.
static void run(size_t per_pass, bool buffer_free) {
    for (int guard = 0; guard < 2000000; guard++) {
        uart_scpi_poll(buffer_free);
        for (size_t i = 0; i < per_pass;) {  // as the DMA: contiguous chunks, at most 7 bytes, so they meet the wrap
            const uint8_t *p;
            size_t n = uart_scpi_tx_peek(&p, per_pass - i < 7 ? per_pass - i : 7);
            if (!n) break;
            CHECK(n <= 7);
            for (size_t k = 0; k < n && outn < sizeof outbuf; k++) outbuf[outn++] = p[k];
            uart_scpi_tx_done(n);
            i += n;
        }
        if (!uart_scpi_busy()) return;
    }
    CHECK(!"link never went idle");
}

static void reset_out(void) { outn = 0; }
static bool out_is(const char *s) { return outn == strlen(s) && memcmp(outbuf, s, outn) == 0; }

static int b64v(char c) {
    return c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52
         : c == '+' ? 62 : c == '/' ? 63 : -1;
}

// "B64 <base64>\r\n" at the start of outbuf -> bytes; returns the count, or -1 for anything malformed
static long unb64(const uint8_t *s, size_t n, uint8_t *dst) {
    if (n < 6 || memcmp(s, "B64 ", 4) || s[n - 2] != '\r' || s[n - 1] != '\n') return -1;
    size_t o = 0;
    uint32_t acc = 0;
    int bits = 0, pad = 0;
    for (size_t i = 4; i < n - 2; i++) {
        if (s[i] == '=') {
            pad++;
            continue;
        }
        int v = b64v((char)s[i]);
        if (v < 0 || pad) return -1;
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            dst[o++] = (uint8_t)(acc >> bits);
            acc &= (1U << bits) - 1U;
        }
    }
    if ((n - 6) % 4U) return -1;  // padded to whole groups
    return (long)o;
}

static bool no_zero_or_high_control(void) {  // text lines only on the UART: no zero bytes anywhere in the reply
    for (size_t i = 0; i < outn; i++) {
        if (outbuf[i] == 0) return false;
    }
    return true;
}

// --- tests -----------------------------------------------------------------------------------------------

static void test_text(void) {
    reset_out();
    feed_str("*IDN?\n");
    run(1, true);
    CHECK(out_is("FreeHDS,HDS25S,SER,0.5\r\n"));
    reset_out();
    feed_str(":test:text?\r\n");  // CR LF from a terminal; any case, short forms
    run(7, true);
    CHECK(out_is("hello 2k\xCE\xA9\r\n"));
    reset_out();
    feed_str(":TEST:TEXT?;:TEST:TEXT?\n");
    run(3, true);
    CHECK(out_is("hello 2k\xCE\xA9;hello 2k\xCE\xA9\r\n"));
    reset_out();
    feed_str(":NOPE?\n");
    run(1, true);
    CHECK(out_is("error\r\n"));
    reset_out();
    feed_str(":SYSTem:ERRor?\n");  // the error queue is shared with USB
    run(1, true);
    CHECK(out_is("-113,\"Undefined header\"\r\n"));
    reset_out();
    feed_str(":NOPE\n\n  \n");  // a set command without a table entry, and empty lines: no reply
    run(1, true);
    CHECK(outn == 0);
    while (scpi_error_pop()) {
    }
}

static void test_binary(void) {
    uint8_t dec[sizeof big + 64];
    for (unsigned i = 0; i < sizeof big; i++) big[i] = (uint8_t)(i * 7U + (i >> 8));
    big[0] = big[1] = 0;

    reset_out();  // small block, in buf
    feed_str(":TEST:SMALL?\n");
    run(2, true);
    long n = unb64(outbuf, outn, dec);
    CHECK(n == 4 + 40 + 1 && !memcmp(dec, "#240", 4) && dec[n - 1] == '\n' && dec[4] == 0 && dec[5] == 1);
    CHECK(no_zero_or_high_control());

    reset_out();  // ext, a block of 5000
    feed_str(":TEST:BIG?\n");
    run(5, true);
    n = unb64(outbuf, outn, dec);
    CHECK(n == 6 + 5000 + 1 && !memcmp(dec, "#45000", 6) && !memcmp(dec + 6, big, 5000) && dec[n - 1] == '\n');
    CHECK(no_zero_or_high_control());
    CHECK(outn == 4 + (size_t)(n + 2) / 3 * 4 + 2);  // "B64 " + padded base64 + CR LF

    reset_out();  // stock's length-prefixed block: no '\n' after it
    feed_str(":TEST:LE32?\n");
    run(11, true);
    n = unb64(outbuf, outn, dec);
    CHECK(n == 4 + 600 && dec[0] == 0x58 && dec[1] == 0x02 && dec[2] == 0 && !memcmp(dec + 4, big, 600));

    CHECK(uart_scpi_is_binary("#3160", 5, false, false));
    CHECK(!uart_scpi_is_binary("2.5e+00;1\n", 10, false, false));
    CHECK(!uart_scpi_is_binary("2k\xCE\xA9\n", 5, false, false));
    CHECK(uart_scpi_is_binary("a\x01", 2, false, false));
    CHECK(uart_scpi_is_binary("ab", 2, true, false));
    CHECK(uart_scpi_is_binary("ab", 2, false, true));
}

static void test_stream(void) {
    for (unsigned i = 0; i < sizeof stream_all; i++) stream_all[i] = (uint8_t)(i * 13U + 5U);
    uint8_t dec[PIECE * PIECES + 64];
    more_calls = 0;
    max_rest = 0;
    reset_out();
    feed_str(":TEST:STREAM?\n");
    run(9, true);
    long n = unb64(outbuf, outn, dec);
    CHECK(n == 3 + (long)(PIECE * PIECES) + 1 && !memcmp(dec, "HDR", 3) && dec[n - 1] == '\n');
    CHECK(n > 0 && !memcmp(dec + 3, stream_all, PIECE * PIECES));
    CHECK(more_calls == PIECES);  // three more pieces, then the call that says it is done
    CHECK(max_rest <= UART_REFILL_AT);                  // the buffer only has room for that much of the last piece
}

static void test_log(void) {
    (void)log_take((char[2048]){0}, 2048, &(uint32_t){0});  // empty the ring
    reset_out();
    feed_str("LOG?\n");
    run(4, true);
    CHECK(out_is("LOG END 0 0\r\n"));

    log_printf("first %d", 1);
    now_ms = 1500;
    log_printf("second %s", "two");
    reset_out();
    feed_str("LOG?\n");
    run(4, true);
    const char *want = "1000 first 1\r\n1500 second two\r\nLOG END 31 0\r\n";
    CHECK(out_is(want));

    reset_out();  // taken: the next dump has nothing; LOG? wins over the lines logged while it ran
    feed_str("LOG?\n");
    run(4, true);
    CHECK(out_is("LOG END 0 0\r\n"));

    for (int i = 0; i < 100; i++) log_printf("line %d filling the ring up with text so that lines are dropped", i);
    reset_out();
    feed_str("LOG?\n");
    run(16, true);
    char *end = strstr((char *)outbuf, "LOG END ");
    CHECK(end != NULL);
    unsigned bytes, dropped;
    CHECK(end && sscanf(end, "LOG END %u %u", &bytes, &dropped) == 2 && dropped > 0 && bytes == (size_t)(end - (char *)outbuf));
    CHECK(no_zero_or_high_control());
}

static void test_interleaved(void) {
    log_printf("for the dump");
    reset_out();
    // Three lines at once: the replies must not mix, whatever the TX pace
    feed_str("LOG?\n:TEST:TEXT?\n*IDN?\n");
    run(3, true);
    char *a = strstr((char *)outbuf, "LOG END ");
    char *b = a ? strstr(a, "\r\nhello") : NULL;
    CHECK(a && b && strstr(b, "\r\nFreeHDS,HDS25S,SER,0.5\r\n") != NULL);
    CHECK(strstr((char *)outbuf, "for the dump\r\n") != NULL);

    // A binary reply, then text, then LOG?: each whole, in order
    reset_out();
    feed_str(":TEST:BIG?\n*IDN?\nLOG?\n");
    run(13, true);
    CHECK(!memcmp(outbuf, "B64 ", 4));
    char *crlf = memchr(outbuf, '\n', outn);
    CHECK(crlf && strncmp(crlf + 1, "FreeHDS,HDS25S,SER,0.5\r\nLOG END ", strlen("FreeHDS,HDS25S,SER,0.5\r\nLOG END ")) == 0);
}

// Two queries back to back (review L1): the second runs while the first's bytes are still in the TX ring, and the record
// buffer is free then; behind a reply still being produced it waits
static void test_back_to_back(void) {
    reset_out();
    probes = 0;
    feed_str(":TEST:TEXT?\n:TEST:PROBE?\n");
    uart_scpi_poll(true);  // nothing drained yet
    CHECK(probes == 1 && probe_busy && !probe_replying);
    run(7, true);
    CHECK(outn > 0 && strstr((char *)outbuf, "probed\r\n") != NULL);
    // a long reply holds the next line off until the buffer is out of it
    reset_out();
    probes = 0;
    feed_str(":TEST:BIG?\n:TEST:PROBE?\n");
    uart_scpi_poll(true);
    CHECK(probes == 0 && uart_scpi_replying());
    run(5, true);
    CHECK(probes == 1 && !probe_replying);
}

static void test_ring_and_long(void) {
    // A line over SCPI_LINE_MAX is dropped whole, with the overrun error queued (no reply), and the next works
    char line[SCPI_LINE_MAX + 40];
    memset(line, 'A', sizeof line);
    line[0] = ':';
    line[sizeof line - 2] = '?';
    line[sizeof line - 1] = '\n';
    reset_out();
    feed(line, sizeof line);
    feed_str(":SYSTem:ERRor?\n");
    run(2, true);
    CHECK(out_is("-363,\"Input buffer overrun\"\r\n"));

    // A line of exactly SCPI_LINE_MAX characters is run
    memset(line, ' ', SCPI_LINE_MAX);
    memcpy(line, ":TEST:TEXT?", 11);
    line[SCPI_LINE_MAX] = '\n';
    reset_out();
    feed(line, SCPI_LINE_MAX + 1);
    run(2, true);
    CHECK(out_is("hello 2k\xCE\xA9\r\n"));

    // More lines than the ring holds while one reply is slow: the first three are answered, the rest dropped
    reset_out();
    feed_str("*IDN?\n*IDN?\n*IDN?\n*IDN?\n*IDN?\n*IDN?\n");
    run(1, true);
    size_t idn = strlen("FreeHDS,HDS25S,SER,0.5\r\n");
    CHECK(outn == 3 * idn);  // three waiting lines fit the ring
    CHECK(scpi_error_pop() == SCPI_ERR_INPUT_OVERRUN);
    while (scpi_error_pop()) {
    }
    reset_out();
    feed_str("*IDN?\n");  // and it recovers
    run(1, true);
    CHECK(outn == idn);
}

static void test_wait_and_loader(void) {
    // The record buffer is in use by a USB reply: the line waits, and runs when it is free
    reset_out();
    feed_str(":TEST:TEXT?\n");
    for (int i = 0; i < 5; i++) uart_scpi_poll(false);
    uint8_t c;
    CHECK(!uart_scpi_tx_pop(&c) && !uart_scpi_busy());
    run(5, true);
    CHECK(out_is("hello 2k\xCE\xA9\r\n"));

    // :SYSTem:LOADer in either form is a request (no reply, not run through the tables, even while waiting)
    CHECK(!uart_scpi_take_loader_request());
    reset_out();
    feed_str(":SYSTem:LOADer\n");
    uart_scpi_poll(false);
    CHECK(uart_scpi_take_loader_request() && !uart_scpi_take_loader_request());
    feed_str("syst:load\r\n");
    run(1, true);
    CHECK(uart_scpi_take_loader_request() && outn == 0);
    feed_str(":SYSTem:LOADer:UPDate\n");  // another command: a normal set
    feed_str(":SYSTem:LOADer?\n");        // a query of it is not the request either
    run(1, true);
    CHECK(!uart_scpi_take_loader_request());
    CHECK(scpi_error_pop() == SCPI_ERR_UNDEFINED_HEADER);
}

static void test_keys(void) {
    reset_out();
    feed_str(":KEY 5\n:SYSTem:KEY F1,1200\n:SYSTem:ERRor?\n");
    run(2, true);
    CHECK(last_key == 1 && !strcmp(key_name, "F1,1200"));
    CHECK(out_is("0,\"No error\"\r\n"));
}

// :SYSTem:UART:BAUD? is answered on this link only (the counters come from uart_link_stats), as text, and is not an SCPI table command
static void test_baud_query(void) {
    reset_out();
    ub_add(&link_stats, 100, false, false);
    ub_add(&link_stats, 0, true, true);
    feed_str(":SYSTem:UART:BAUD?\n");
    run(3, true);
    CHECK(out_is("1500000,100,1,1,0,0,0\r\n"));
    reset_out();
    feed_str(":SYSTem:UART:BAUD 115200\n:SYSTem:ERRor?\n");  // the set form is not a command
    run(3, true);
    CHECK(out_is("-113,\"Undefined header\"\r\n"));
}

// XOFF from the bridge: the interrupt gets no byte while it holds us, the reply is whole after XON, and a silent bridge cannot
// hold the link for ever
static void test_flow(void) {
    struct uart_stats st = {0};
    uint32_t t = 10000;
    reset_out();
    uart_scpi_flow_tick(t, &st);
    feed_str(":TEST:TEXT?\n");
    uart_scpi_poll(true);
    uint8_t c;
    CHECK(uart_scpi_tx_pop(&c));  // the reply is on its way: two bytes out ...
    outbuf[outn++] = c;
    CHECK(uart_scpi_tx_pop(&c));
    outbuf[outn++] = c;
    uart_scpi_flow_ctl(UART_XOFF, &st);  // ... then the bridge says stop
    CHECK(!uart_scpi_tx_pop(&c) && uart_scpi_busy());
    unsigned k0 = kicks;
    for (int i = 0; i < 5; i++) {
        t += 100;
        uart_scpi_flow_tick(t, &st);
        uart_scpi_poll(true);
        CHECK(!uart_scpi_tx_pop(&c) && st.pauses == 1);
    }
    CHECK(kicks == k0);  // nothing to kick while it waits
    uart_scpi_flow_ctl(UART_XON, &st);
    uart_scpi_poll(true);
    CHECK(kicks > k0);  // the transmitter is started again
    run(5, true);
    CHECK(out_is("hello 2k\xCE\xA9\r\n") && st.pause_ms_max == 500);
    // no XON: the timeout ends it
    reset_out();
    uart_scpi_flow_ctl(UART_XOFF, &st);
    feed_str("*IDN?\n");
    uart_scpi_poll(true);
    CHECK(!uart_scpi_tx_pop(&c));
    t += UART_FLOW_TIMEOUT_MS;
    uart_scpi_flow_tick(t, &st);
    CHECK(st.pause_timeouts == 1);
    run(5, true);
    CHECK(out_is("FreeHDS,HDS25S,SER,0.5\r\n"));
}

int main(void) {
    scpi_init("SER", "0.5");
    SCPI_REGISTER(cmds);
    test_text();
    test_binary();
    test_stream();
    test_log();
    test_interleaved();
    test_back_to_back();
    test_ring_and_long();
    test_wait_and_loader();
    test_keys();
    test_baud_query();
    test_flow();
    CHECK(kicks > 0);
    printf("%s\n", fails ? "uart_scpi: FAILED" : "uart_scpi: OK");
    return fails != 0;
}
