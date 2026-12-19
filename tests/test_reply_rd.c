// reply_rd.c: a reply's three parts read in any piece size, a streamed binary part refilled as USB (whole packets) and
// USART0 (a byte at a time) read it, the producer's contract, a drop.
#include <stdio.h>
#include <string.h>

#include "reply_rd.h"

static int fails;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                     \
        }                                                                \
    } while (0)

// A producer of TOTAL bytes (byte k is k * 7 + 3) in pieces of up to PIECE, in a buffer of CAP as the screenshot's
static uint8_t pbuf[600];
static size_t total, made, piece, max_rest, drops, calls;
static size_t producer(const uint8_t *rest, size_t rest_n, const uint8_t **next) {
    if (!next) {
        drops++;
        return 0;
    }
    calls++;
    if (rest_n > max_rest) max_rest = rest_n;
    size_t k = total - made < piece ? total - made : piece;
    if (rest_n + k > sizeof pbuf) k = sizeof pbuf - rest_n;
    if (!k) return rest_n;  // done: the rest stays where it is (the contract: returning rest_n ends the stream)
    if (rest_n) memmove(pbuf, rest, rest_n);
    for (size_t j = 0; j < k; j++) pbuf[rest_n + j] = (uint8_t)((made + j) * 7U + 3U);
    made += k;
    *next = pbuf;
    return rest_n + k;
}

static void producer_reset(size_t n, size_t p) {
    total = n, piece = p, made = 0, max_rest = 0, drops = 0, calls = 0;
}

// Reads R to the end in pieces of STEP, refilling below AT as a link does; the bytes into OUT
static size_t drain(struct reply_rd *r, uint8_t *out, size_t cap, size_t step, size_t at) {
    size_t n = 0;
    for (int guard = 0; guard < 100000; guard++) {
        if (reply_rd_low(r, at)) {
            const uint8_t *next;
            size_t k = reply_rd_fetch(r, &next);
            reply_rd_apply(r, k, next);
            continue;
        }
        size_t k = reply_rd_take(r, out + n, cap - n < step ? cap - n : step);
        if (!k) break;
        n += k;
    }
    return n;
}

int main(void) {
    uint8_t got[4096];
    struct reply_rd r;

    // Text alone, read in pieces of every size from 1 to 9
    for (size_t step = 1; step < 10; step++) {
        char buf[] = "1.234E+00\n";
        scpi_out_t o = {.buf = buf, .cap = sizeof buf, .len = strlen(buf)};
        reply_rd_start(&r, &o);
        size_t n = drain(&r, got, sizeof got, step, 64);
        CHECK(n == strlen(buf) && !memcmp(got, buf, n));
        CHECK(reply_rd_take(&r, got, 8) == 0);
    }

    // A block: header, binary part, and the '\n' scpi_execute asks for
    {
        char hdr[] = "#15";
        static const uint8_t body[] = {0, 1, 2, '\n', 255};
        scpi_out_t o = {.buf = hdr, .len = 3, .ext = body, .ext_len = 5, .tail_nl = true};
        reply_rd_start(&r, &o);
        size_t n = drain(&r, got, sizeof got, 4, 64);
        CHECK(n == 9 && !memcmp(got, "#15", 3) && !memcmp(got + 3, body, 5) && got[8] == '\n');
    }

    // Any three pieces (USART0's text with "\r\n")
    reply_rd_set(&r, (const uint8_t *)"OK", 2, NULL, 0, NULL, (const uint8_t *)"\r\n", 2);
    CHECK(drain(&r, got, sizeof got, 1, 1) == 4 && !memcmp(got, "OK\r\n", 4));

    // A streamed binary part, read as USB reads it (64-byte packets, refilled below 64) and as USART0 (a byte at a
    // time, refilled at 96 or fewer): every byte once, in order; the rest handed back is under the threshold
    static const struct {
        size_t total, piece, step, at;
    } streams[] = {{3000, 200, 64, 64}, {3000, 37, 64, 64}, {1000, 500, 64, 64}, {2500, 150, 1, 97}, {777, 13, 1, 97},
                   {0, 100, 64, 64}, {64, 64, 64, 64}};
    for (unsigned s = 0; s < sizeof streams / sizeof streams[0]; s++) {
        producer_reset(streams[s].total, streams[s].piece);
        char hdr[] = "#0";
        const uint8_t *first;
        size_t first_n = producer(NULL, 0, &first);
        scpi_out_t o = {.buf = hdr, .len = 2, .ext = first, .ext_len = first_n, .tail_nl = true, .more = producer};
        reply_rd_start(&r, &o);
        size_t n = drain(&r, got, sizeof got, streams[s].step, streams[s].at);
        bool same = n == 2 + streams[s].total + 1 && !memcmp(got, "#0", 2) && got[n - 1] == '\n';
        for (size_t k = 0; same && k < streams[s].total; k++) same = got[2 + k] == (uint8_t)(k * 7U + 3U);
        if (!same) {
            size_t k = 0;
            while (k < streams[s].total && got[2 + k] == (uint8_t)(k * 7U + 3U)) k++;
            fprintf(stderr, "stream %u: %zu bytes, first difference at %zu\n", s, n, k);
        }
        CHECK(same);
        CHECK(max_rest < streams[s].at && r.more == NULL && drops == 0);
    }

    // While the producer may add more, take stops at the binary part's end instead of sending the closing byte
    producer_reset(100, 10);
    {
        const uint8_t *first;
        size_t first_n = producer(NULL, 0, &first);
        scpi_out_t o = {.buf = NULL, .len = 0, .ext = first, .ext_len = first_n, .tail_nl = true, .more = producer};
        reply_rd_start(&r, &o);
        CHECK(reply_rd_take(&r, got, 64) == 10 && reply_rd_take(&r, got, 64) == 0 && reply_rd_low(&r, 1));
        // A drop tells the producer once and leaves nothing to send
        reply_rd_drop(&r);
        CHECK(drops == 1 && r.more == NULL && reply_rd_take(&r, got, 64) == 0 && !reply_rd_low(&r, 64));
        reply_rd_drop(&r);  // nothing streaming: the producer is not told again
        CHECK(drops == 1);
    }

    if (fails) {
        fprintf(stderr, "%d failures\n", fails);
        return 1;
    }
    printf("reply_rd: ok\n");
    return 0;
}
