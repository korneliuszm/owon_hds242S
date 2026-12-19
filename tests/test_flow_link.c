// The USART0 link in both directions with flow control: the scope's real code (uart_scpi.c's reply and TX ring, the TX
// interrupt's pause, uart_rx.c's DMA ring and flow bytes, uart_flow.c) against the BLE bridge's real flow.h, fifo.h and
// b64rx.h (bridge/main), on a model of the wire, the bridge's UART driver ring and a
// slow radio. A 153,600-byte reply (204,816 base64 characters on the wire) must reach the host as USB carries it, whole, in
// order, with nothing lost at the bridge, for radios slower than the line, a small FIFO, a slow main loop, lost XON/XOFF bytes; a bridge that goes
// silent after XOFF must not hold the scope for more than its 1 s timeout.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "b64rx.h"
#include "fifo.h"
#include "flow.h"
#include "log.h"
#include "line_rx.h"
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

_Static_assert(FLOW_XON == UART_XON && FLOW_XOFF == UART_XOFF, "the two ends send and strip the same bytes");
_Static_assert(4U * FLOW_REPEAT_MS <= UART_FLOW_TIMEOUT_MS, "the bridge repeats XOFF four times inside the scope's timeout");

// --- the scope's reply: a streamed block, as DISP:DATA? ---------------------------------------------------------

#define SHOT 153600U
#define PIECE 3840U
static uint8_t shot[SHOT];
static uint8_t piece_buf[PIECE + 200U];
static size_t shot_pos;

static size_t shot_more(const uint8_t *rest, size_t rest_n, const uint8_t **next) {
    if (!next || shot_pos >= SHOT) return rest_n;
    size_t n = SHOT - shot_pos < PIECE ? SHOT - shot_pos : PIECE;
    if (rest_n) memmove(piece_buf, rest, rest_n);
    memcpy(piece_buf + rest_n, shot + shot_pos, n);
    shot_pos += n;
    *next = piece_buf;
    return rest_n + n;
}

static int q_shot(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    shot_pos = PIECE;
    memcpy(piece_buf, shot, PIECE);
    scpi_out_str(out, "HDR");
    out->ext = piece_buf;
    out->ext_len = PIECE;
    out->more = shot_more;
    return SCPI_OK;
}

static const scpi_cmd_t cmds[] = {{":TEST:SHOT", NULL, q_shot, NULL}};

static uint32_t now_ms;
uint32_t board_millis(void) { return now_ms; }

// --- the scope's receive path ----------------------------------------------------------------------------------------

#define RING 2048U
static struct {
    uint8_t mem[RING];
    uint32_t pos;
    bool tc;
} dma;
static struct uart_rx rx;
static bool tx_irq;
void uart_scpi_kick(void) { tx_irq = true; }
const struct uart_stats *uart_link_stats(void) { return &rx.st; }

static void dma_store(uint8_t b) {
    dma.mem[dma.pos] = b;
    if (++dma.pos == RING) dma.pos = 0, dma.tc = true;
}

static void scope_pass(uint32_t ms) {  // uart_link_poll(), then the main loop's SCPI step
    now_ms = ms;
    uart_scpi_flow_tick(ms, &rx.st);
    uint32_t cnt = RING - dma.pos;
    bool tc = dma.tc;
    dma.tc = false;
    uart_rx_poll(&rx, cnt, tc, false, false, uart_scpi_rx);
    uart_scpi_poll(true);
}

// --- the bridge and the wire -----------------------------------------------------------------------------------------

struct sim {
    uint32_t fifo_cap;
    uint32_t radio_bps, radio_ms;  // what the radio carries, and the connection interval
    uint32_t pass_ms;              // the scope's main loop: one pass per this many ms
    int lose_xons, lose_xoffs;     // flow bytes lost on the way to the scope
    bool no_flow;                  // the bridge never sends any (the build before this one)
    bool bridge_silent;            // after its first XOFF the bridge sends nothing more, as if it had reset
};

struct result {
    uint32_t ms, lost, ring_peak, fifo_peak, out_n;
    uint32_t pauses, timeouts, longest, xoffs, xons, repeats;
    bool whole, finished;
};

#define DRV_RING 8192U
static uint8_t out[400000];

static struct result run(const struct sim *s) {
    static uint8_t fmem[131072 + 4096];
    static uint8_t drv[DRV_RING];  // the bridge's UART driver ring
    struct fifo q;
    struct flow f;
    struct b64rx dec;
    struct result r = {0};
    b64rx_init(&dec);
    fifo_init(&q, fmem, s->fifo_cap);
    flow_init(&f, s->fifo_cap);
    memset(&dma, 0, sizeof dma);
    uart_rx_init(&rx, dma.mem, RING);
    rx.ctl = uart_scpi_flow_ctl;
    tx_irq = false;
    now_ms = 1000;
    uint32_t dh = 0, dt = 0, out_n = 0, credit = 0;  // driver ring head and tail; bytes handed to the radio's side; radio credit
    int xons_left = s->lose_xons, xoffs_left = s->lose_xoffs;
    bool silent = false;
    struct {
        double at;
        uint8_t b;
    } wire[16];  // flow bytes on their way to the scope
    unsigned nw = 0;

    for (const char *c = ":TEST:SHOT?\n"; *c; c++) uart_scpi_rx(*c, false);
    scope_pass(now_ms);

    const double byte_ms = 10000.0 / UART_LINK_BAUD;  // 8N1: ten bit times
    double t = 0, tx_next = 0, next_pass = 0, next_task = 0, next_radio = 0;
    for (; t < 120000; t += byte_ms) {
        if (t >= next_pass) {
            scope_pass(1000U + (uint32_t)t);
            next_pass += s->pass_ms;
        }
        if (tx_irq && t >= tx_next) {  // the transmit interrupt: a byte every ten bit times while the ring has some
            uint8_t b;
            if (uart_scpi_tx_pop(&b)) {
                tx_next = t + byte_ms;
                if (dh - dt < DRV_RING) drv[dh++ % DRV_RING] = b;
                else r.lost++;
                if (dh - dt > r.ring_peak) r.ring_peak = dh - dt;
            } else {
                tx_irq = false;
            }
        }
        for (unsigned i = 0; i < nw;) {  // flow bytes arriving at the scope's DMA
            if (wire[i].at <= t) {
                dma_store(wire[i].b);
                wire[i] = wire[--nw];
            } else {
                i++;
            }
        }
        if (t >= next_task) {  // the bridge's UART task, every ms: the driver ring, B64 lines decoded, into the FIFO; the flow check
            next_task += 1.0;
            while (dh != dt) {
                uint8_t buf[1024], host[sizeof buf + B64RX_SLACK];
                uint32_t room = s->fifo_cap - fifo_level(&q);  // what is taken fits once decoded: the rest waits in the ring
                uint32_t n = dh - dt < sizeof buf ? dh - dt : (uint32_t)sizeof buf;
                if (room <= B64RX_SLACK) break;
                if (n > room - B64RX_SLACK) n = room - B64RX_SLACK;
                for (uint32_t i = 0; i < n; i++) buf[i] = drv[(dt + i) % DRV_RING];
                uint32_t m = (uint32_t)b64rx_feed(&dec, buf, n, host);
                CHECK(fifo_put(&q, host, m) == m);
                dt += n;
            }
            if (!s->no_flow && !silent) {
                enum flow_action a = flow_step(&f, fifo_level(&q), (uint32_t)t);
                if (a != FLOW_NONE) {
                    r.xoffs += a == FLOW_SEND_XOFF;
                    r.xons += a == FLOW_SEND_XON;
                    r.repeats += a == FLOW_REPEAT_XOFF || a == FLOW_REPEAT_XON;
                    bool lose = (a == FLOW_SEND_XON && xons_left > 0 && xons_left--) ||
                                (a == FLOW_SEND_XOFF && xoffs_left > 0 && xoffs_left--);
                    if (!lose && nw < 16) {
                        wire[nw].at = t + byte_ms;
                        wire[nw++].b = flow_byte(a);
                    }
                    if (a == FLOW_SEND_XOFF && s->bridge_silent) silent = true;
                }
            }
        }
        if (t >= next_radio) {  // the radio: one burst per connection event
            next_radio += s->radio_ms;
            credit = s->radio_bps * s->radio_ms / 1000U;
        }
        while (credit && fifo_level(&q)) {  // the notifications of up to 244 bytes
            const uint8_t *p;
            uint32_t k = fifo_peek(&q, &p);
            if (k > 244) k = 244;
            if (k > credit) k = credit;
            if (out_n + k <= sizeof out) memcpy(out + out_n, p, k);
            out_n += k;
            credit -= k;
            fifo_take(&q, k);
        }
        if (!uart_scpi_busy() && dh == dt && !fifo_level(&q) && nw == 0 && t > 100) break;
    }
    r.ms = (uint32_t)t;
    r.fifo_peak = q.peak;
    r.out_n = out_n;
    r.pauses = rx.st.pauses;
    r.timeouts = rx.st.pause_timeouts;
    r.longest = rx.st.pause_ms_max;
    r.finished = !uart_scpi_busy();
    // the host gets the reply as USB carries it: header, block, the \n scpi_execute asks for; the B64 line decoded whole
    r.whole = out_n == SHOT + 4U && !memcmp(out, "HDR", 3) && !memcmp(out + 3, shot, SHOT) && out[SHOT + 3] == '\n' &&
              dec.lines == 1 && dec.bad == 0;
    return r;
}

static void show(const char *what, const struct sim *s, const struct result *r) {
    printf("%-34s FIFO %6u radio %5u B/s pass %2u ms: %5u ms, lost %u, ring peak %u, FIFO peak %u, XOFF %u XON %u repeats %u, "
           "scope pauses %u (longest %u ms, timeouts %u)\n", what, s->fifo_cap, s->radio_bps, s->pass_ms, r->ms, r->lost,
           r->ring_peak, r->fifo_peak, r->xoffs, r->xons, r->repeats, r->pauses, r->longest, r->timeouts);
}

int main(void) {
    scpi_init("SER", "0.5");
    SCPI_REGISTER(cmds);
    for (size_t i = 0; i < SHOT; i++) shot[i] = (uint8_t)(i * 7U + 3U + (i >> 8));
    struct sim base = {.fifo_cap = 131072, .radio_bps = 20000, .radio_ms = 30, .pass_ms = 5};
    struct result r;

    r = run(&base);
    show("128 KB FIFO", &base, &r);
    CHECK(r.whole && r.lost == 0 && r.timeouts == 0 && r.ms < 12000);

    struct sim s = base;
    s.fifo_cap = 65536;
    r = run(&s);
    show("64 KB FIFO", &s, &r);
    CHECK(r.whole && r.lost == 0 && r.timeouts == 0 && r.pauses >= 1);

    s = base;
    s.fifo_cap = 8192;
    r = run(&s);
    show("8 KB floor, scope held many times", &s, &r);
    CHECK(r.whole && r.lost == 0 && r.timeouts == 0 && r.pauses > 20 && r.ring_peak < DRV_RING);
    CHECK(r.pauses == r.xoffs);  // every XOFF the bridge sent paused the scope once

    s = base;
    s.fifo_cap = 8192;
    s.radio_bps = 8000;
    s.radio_ms = 15;
    r = run(&s);
    show("8 KB, an 8 kB/s radio", &s, &r);
    CHECK(r.whole && r.lost == 0 && r.timeouts == 0);

    s = base;
    s.fifo_cap = 16384;
    s.pass_ms = 30;  // the scope's loop busy with a frame between passes
    r = run(&s);
    show("16 KB, scope pass 30 ms", &s, &r);
    CHECK(r.whole && r.lost == 0 && r.timeouts == 0);

    s = base;
    s.fifo_cap = 8192;
    s.pass_ms = 50;  // far slower than anything the screenshot path does (an Auto Setup step)
    r = run(&s);
    show("8 KB, scope pass 50 ms", &s, &r);
    CHECK(r.whole && r.lost == 0 && r.timeouts == 0);

    s = base;
    s.fifo_cap = 65536;
    s.lose_xons = 2;  // the repeats bring the scope back, not its timeout
    s.lose_xoffs = 1;
    r = run(&s);
    show("lost XON x2 and XOFF x1", &s, &r);
    CHECK(r.whole && r.lost == 0 && r.timeouts == 0);

    s = base;
    s.fifo_cap = 16384;
    s.lose_xons = 3;
    r = run(&s);
    show("16 KB, lost XON x3", &s, &r);
    CHECK(r.whole && r.lost == 0 && r.timeouts == 0);

    s = base;
    s.fifo_cap = 65536;
    s.bridge_silent = true;  // the bridge resets after XOFF: the scope goes on by itself, once, after 1 s
    r = run(&s);
    show("bridge silent after XOFF", &s, &r);
    CHECK(r.finished && r.timeouts >= 1 && r.longest >= UART_FLOW_TIMEOUT_MS && r.longest < UART_FLOW_TIMEOUT_MS + 100U);

    s = base;
    s.fifo_cap = 8192;
    s.no_flow = true;  // the bridge as it was: this is what the fix is for
    r = run(&s);
    show("no flow control (as before)", &s, &r);
    CHECK(!r.whole && r.lost > 0 && r.pauses == 0);

    printf("%s\n", fails ? "flow_link: FAILED" : "flow_link: OK");
    return fails != 0;
}
