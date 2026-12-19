#include "uart_scpi.h"

#include <string.h>

#include "line_rx.h"
#include "log.h"
#include "reply_rd.h"
#include "scpi.h"
#include "scrpng.h"
#include "uart_baud.h"
#include "uart_flow.h"

#define REFILL_AT UART_REFILL_AT
_Static_assert(REFILL_AT <= SCRPNG_RESERVE_MAX, "the screenshot's piece fits in front of the encoder's scratch with the rest kept");

static struct line_rx rx;
static volatile uint32_t rx_lines;
static bool loader_asked;
static char reply_buf[UART_SCPI_REPLY_CAP];
char *uart_scpi_reply_buf(void) { return reply_buf; }
static char trailer[48];  // "LOG END ..." text

// TX ring: head moves in main, tail in the USART interrupt once a transfer has gone out (free-running)
static uint8_t ring[UART_TX_RING];
static volatile uint32_t head, tail;

// IDLE; TEXT: the segments below, as text; LOG_BODY: the log's lines, then its trailer as TEXT; B64: "B64 ", then
// the segments as base64; EOL: B64's "\r\n" waits for room
static enum { IDLE, TEXT, LOG_BODY, B64, EOL } state;
static struct reply_rd rep;
static unsigned prefix_sent;
static struct uart_flow flow;  // XOFF from the bridge: the TX interrupt sends nothing meanwhile

static uint32_t room(void) { return UART_TX_RING - (head - tail); }

static void put(uint8_t c) {
    ring[head & (UART_TX_RING - 1U)] = c;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);  // the byte before the index that publishes it
    head = head + 1U;
}

bool uart_scpi_rx_room(void) { return !line_rx_full(&rx); }

void uart_scpi_rx(char c, bool error) {
    line_rx_byte(&rx, c, error);
    if (c == '\n') rx_lines++;
}

void uart_scpi_flow_tick(uint32_t now_ms, struct uart_stats *st) { uart_flow_tick(&flow, st, now_ms); }
void uart_scpi_flow_ctl(uint8_t c, struct uart_stats *st) { uart_flow_ctl(&flow, st, c); }

size_t uart_scpi_tx_peek(const uint8_t **p, size_t max) {
    if (flow.paused || tail == head) return 0;  // 0 also stops the sender: the kick after a pause starts it again
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    uint32_t at = tail & (UART_TX_RING - 1U), n = head - tail;
    if (n > UART_TX_RING - at) n = UART_TX_RING - at;  // contiguous, up to the ring's end
    *p = &ring[at];
    return n < max ? n : max;
}

void uart_scpi_tx_done(size_t n) { tail = tail + (uint32_t)n; }

bool uart_scpi_tx_pop(uint8_t *c) {
    const uint8_t *p;
    if (!uart_scpi_tx_peek(&p, 1)) return false;
    *c = *p;
    uart_scpi_tx_done(1);
    return true;
}

bool uart_scpi_busy(void) { return state != IDLE || head != tail; }
bool uart_scpi_replying(void) { return state != IDLE; }
uint32_t uart_scpi_lines(void) { return rx_lines; }

bool uart_scpi_take_loader_request(void) {
    bool asked = loader_asked;
    loader_asked = false;
    return asked;
}

bool uart_scpi_is_binary(const char *buf, size_t len, bool ext, bool raw) {
    if (ext || raw) return true;
    if (len >= 2 && buf[0] == '#' && buf[1] >= '0' && buf[1] <= '9') return true;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)buf[i];
        if ((c < 0x20 && c != '\n' && c != '\r' && c != '\t') || c == 0x7FU) return true;
    }
    return false;
}

// --- the reply's bytes ---------------------------------------------------------------------------------------

// Main context. The binary part may be streamed (scpi_out_t.more): at REFILL_AT bytes or fewer before its end, the
// producer moves that rest to its buffer's start and adds the next piece, or the reply has no more.
static bool src_get(uint8_t *c) {
    if (reply_rd_low(&rep, REFILL_AT + 1U)) {
        const uint8_t *next;
        size_t n = reply_rd_fetch(&rep, &next);
        reply_rd_apply(&rep, n, next);
    }
    return reply_rd_take(&rep, c, 1) == 1;
}

static const uint8_t crlf[] = {'\r', '\n'};

static void start_reply(const scpi_out_t *out) {
    bool bin = uart_scpi_is_binary(out->buf, out->len, out->ext != NULL, out->raw);
    if (bin) {  // the bytes USB would send: buf, ext, and the '\n' after ext when scpi_execute asked for it
        reply_rd_start(&rep, out);
        prefix_sent = 0;
        state = B64;
    } else {  // text ends in "\r\n" as stock's UART and the loader
        size_t n = out->len && out->buf[out->len - 1] == '\n' ? out->len - 1 : out->len;
        reply_rd_set(&rep, (const uint8_t *)out->buf, n, NULL, 0, NULL, crlf, sizeof crlf);
        state = TEXT;
    }
}

static const char b64tab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void pump(void) {
    uint32_t h0 = head;
    uint8_t c;
    switch (state) {
    case TEXT:
        while (room() > 0) {
            if (!src_get(&c)) {
                state = IDLE;
                break;
            }
            put(c);
        }
        break;
    case LOG_BODY:
        while (room() > 0) {
            uint8_t tmp[32];
            uint32_t r = room();
            size_t n = log_dump_read(tmp, r < sizeof tmp ? r : sizeof tmp);
            if (n == 0) {  // the dump is out: its trailer, as a text reply
                size_t tn = log_dump_trailer(trailer, sizeof trailer);
                reply_rd_set(&rep, (const uint8_t *)trailer, tn, NULL, 0, NULL, crlf, sizeof crlf);
                state = TEXT;
                break;
            }
            for (size_t i = 0; i < n; i++) put(tmp[i]);
        }
        break;
    case B64:
        while (prefix_sent < 4 && room() > 0) put((uint8_t)"B64 "[prefix_sent++]);
        while (prefix_sent == 4 && room() >= 4) {
            uint8_t b[3] = {0, 0, 0};
            unsigned k = 0;
            while (k < 3 && src_get(&b[k])) k++;
            if (k == 0) {
                state = EOL;
                break;
            }
            uint32_t v = (uint32_t)b[0] << 16 | (uint32_t)b[1] << 8 | b[2];
            put((uint8_t)b64tab[v >> 18 & 63U]);
            put((uint8_t)b64tab[v >> 12 & 63U]);
            put(k > 1 ? (uint8_t)b64tab[v >> 6 & 63U] : (uint8_t)'=');
            put(k > 2 ? (uint8_t)b64tab[v & 63U] : (uint8_t)'=');
            if (k < 3) {
                state = EOL;
                break;
            }
        }
        break;
    default: break;
    }
    if (state == EOL && room() >= 2) {
        put('\r');
        put('\n');
        state = IDLE;
    }
    if (head != h0) uart_scpi_kick();
}

// --- lines ---------------------------------------------------------------------------------------------------

// ":SYSTem:LOADer" in its long or short form, any case, alone on the line
static bool is_loader_command(const char *line, size_t len) {
    const char *p = line, *end = line + len;
    if (p < end && *p == ':') p++;
    const char *colon = memchr(p, ':', (size_t)(end - p));
    return colon && scpi_mnemonic_match("SYSTem", 6, p, (size_t)(colon - p)) &&
           scpi_mnemonic_match("LOADer", 6, colon + 1, (size_t)(end - colon - 1));
}

static uint32_t host_lines, host_seen, host_at;
static bool host_any;

bool uart_scpi_host_recent(uint32_t now_ms) {
    if (host_lines != host_seen) {
        host_seen = host_lines;
        host_at = now_ms;
        host_any = true;
    }
    return host_any && now_ms - host_at < UART_SCPI_HOST_MS;
}

void uart_scpi_poll(bool buffer_free) {
    if (uart_flow_take_resume(&flow) && head != tail) uart_scpi_kick();
    uint32_t lost = rx.lost;
    if (lost) {  // a line was dropped whole: the error queue says so
        rx.lost -= lost;
        scpi_error_push(SCPI_ERR_INPUT_OVERRUN);
    }
    if (state != IDLE) pump();
    while (state == IDLE) {
        char *line = (char *)line_rx_peek(&rx);
        if (!line) break;
        size_t len = strlen(line);
        if (len < 17 || memcmp(line, ":SYST:CLOC:SYNC? ", 17) != 0) host_lines++;
        if (is_loader_command(line, len)) {
            loader_asked = true;  // no reply, as over USB; main jumps to the loader
        } else if (!buffer_free) {
            break;  // a USB reply or the drive is using the shared buffer (and the record buffer): the line waits
        } else if (ub_line(uart_link_stats(), line, len, reply_buf, sizeof reply_buf)) {  // only over this link
            scpi_out_t out = {.buf = reply_buf, .cap = sizeof reply_buf, .len = strlen(reply_buf)};
            reply_buf[out.len++] = '\n';
            start_reply(&out);
        } else if (len == 4 && memcmp(line, "LOG?", 4) == 0) {
            log_dump_begin();
            state = LOG_BODY;
        } else {
            scpi_out_t out = {.buf = reply_buf, .cap = sizeof reply_buf};
            if (scpi_execute(line, len, &out)) start_reply(&out);
        }
        line_rx_release(&rx);
        if (state != IDLE) pump();
    }
}
