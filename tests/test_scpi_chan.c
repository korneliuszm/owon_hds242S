// scpi_chan.c: two links feeding one parser. Lines arrive in packets of 64 and 32 bytes, replies come back one at a time
// and always for the link the line came from; an over-long line is dropped whole and counted; a full buffer is run.
#include <stdio.h>
#include <string.h>

#include "scpi_chan.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static int q_echo(const scpi_req_t *req, scpi_out_t *out) {
    scpi_out_str(out, req->params);
    return SCPI_OK;
}
static const scpi_cmd_t cmds[] = {{"ECHO", NULL, q_echo, NULL}};

static uint8_t bufa[SCPI_LINE_MAX + 64], bufb[SCPI_LINE_MAX + 32];
static struct scpi_chan A, B;
static struct scpi_chan *const chans[2] = {&A, &B};
static unsigned rearms[2];
static void rearm(struct scpi_chan *c) {
    c->ready = false;
    rearms[c == &B]++;
}

// The interrupt: the packets of a stream, as many as the channel accepts (one that is ready stays NAK)
static size_t feed(struct scpi_chan *c, const char *s, size_t n) {
    size_t done = 0;
    while (done < n && !c->ready) {
        size_t k = n - done < c->mps ? n - done : c->mps;
        chan_rx(c, (const uint8_t *)s + done, k);
        done += k;
    }
    return done;
}

static char got[16][600];
static int who[16];
static unsigned ngot;

static void drain(void) {
    static char rep[600];
    unsigned rr = 0;
    for (;;) {
        scpi_out_t out = {.buf = rep, .cap = sizeof rep};
        int i = chans_poll(chans, 2, &rr, &out, rearm);
        if (i < 0) break;
        CHECK(ngot < 16);
        rep[out.len] = 0;
        memcpy(got[ngot], rep, out.len + 1);
        who[ngot++] = i;
    }
}

// --- IEEE 488.2 definite-length blocks (SOUR:ARB:DATA's): a fake block command ----------------------------------

static uint8_t blk_data[4096];
static size_t blk_got;
static uint32_t blk_announced;
static int blk_begins, blk_ends, blk_aborts, blk_refuse;
static const void *blk_owner;

static int b_begin(const void *owner, uint32_t bytes) {
    blk_begins++;
    blk_announced = bytes;
    blk_got = 0;
    blk_owner = owner;
    return blk_refuse;
}
static void b_data(const void *owner, const uint8_t *p, size_t n) {
    CHECK(owner == blk_owner && blk_got + n <= sizeof blk_data);
    memcpy(blk_data + blk_got, p, n);
    blk_got += n;
}
static int b_end(const void *owner) {
    CHECK(owner == blk_owner && blk_got == blk_announced);
    blk_ends++;
    return 0;
}
static void b_abort(const void *owner) {
    CHECK(owner == blk_owner);
    blk_aborts++;
}
static const struct chan_block_cmd blk_cmd = {":BLKdata", b_begin, b_data, b_end, b_abort};

// The whole stream, as a host sends it: packets while the endpoint takes them, the main loop in between
static void send_all(struct scpi_chan *c, const void *s, size_t n) {
    size_t sent = 0;
    for (unsigned guard = 0; guard < 1000 && sent < n; guard++) {
        sent += feed(c, (const char *)s + sent, n - sent);
        drain();
    }
    CHECK(sent == n);
    drain();
}

static void reset_counts(void) {
    ngot = 0;
    blk_begins = blk_ends = blk_aborts = blk_refuse = 0;
    blk_got = 0;
    while (scpi_error_pop()) {
    }
}

static void blocks(void) {
    chan_block_cmd(&blk_cmd);

    // a block with LF, CR, '#', quotes and NUL in it, after a query on its line, then CR LF and the next line
    reset_counts();
    static const char s1[] = "ECHO? pre;:BLKDATA #210\n\r#19\"'\0xy\r\nECHO? post\n";
    send_all(&B, s1, sizeof s1 - 1);
    CHECK(ngot == 2 && strcmp(got[0], "pre\n") == 0 && strcmp(got[1], "post\n") == 0);
    CHECK(blk_begins == 1 && blk_ends == 1 && blk_aborts == 0 && blk_got == 10);
    CHECK(memcmp(blk_data, "\n\r#19\"'\0xy", 10) == 0);
    CHECK(scpi_error_pop() == 0);

    // 2048 bytes of every value through 64-byte packets: far longer than a line
    reset_counts();
    static uint8_t big[2100];
    memcpy(big, "BLK #42048", 10);
    for (int i = 0; i < 2048; i++) big[10 + i] = (uint8_t)(i * 7 + (i >> 8));
    memcpy(big + 2058, "\nECHO? after\n", 13);
    send_all(&A, big, 2071);
    CHECK(blk_ends == 1 && blk_got == 2048 && memcmp(blk_data, big + 10, 2048) == 0);
    CHECK(ngot == 1 && strcmp(got[0], "after\n") == 0 && scpi_error_pop() == 0);

    // #0 (indefinite) and a malformed length: -161, the line dropped, the next one runs
    reset_counts();
    send_all(&B, "BLK #0abc\nECHO? x\n", 18);
    CHECK(blk_begins == 0 && ngot == 1 && strcmp(got[0], "x\n") == 0 && scpi_error_pop() == CHAN_ERR_BLOCK);
    reset_counts();
    send_all(&B, "BLK #2x5abcde\nECHO? x\n", 22);
    CHECK(blk_begins == 0 && ngot == 1 && scpi_error_pop() == CHAN_ERR_BLOCK);

    // a byte between the block and its LF: -161, cut short, the rest of the line dropped
    reset_counts();
    send_all(&B, "BLK #13abc;ECHO? no\nECHO? yes\n", 30);
    CHECK(blk_aborts == 1 && blk_ends == 0 && ngot == 1 && strcmp(got[0], "yes\n") == 0);
    CHECK(scpi_error_pop() == CHAN_ERR_BLOCK && scpi_error_pop() == 0);

    // to another command -168, to the query -108, beside another argument -104: its bytes are skipped
    reset_counts();
    send_all(&B, "ECHO #13a\nb\nECHO? ok\n", 21);
    CHECK(blk_begins == 0 && ngot == 1 && strcmp(got[0], "ok\n") == 0 && scpi_error_pop() == CHAN_ERR_BLOCK_NOT_ALLOWED);
    reset_counts();
    send_all(&B, "BLK? #13abc\n", 12);
    CHECK(blk_begins == 0 && scpi_error_pop() == SCPI_ERR_PARAM_NOT_ALLOWED);
    reset_counts();
    send_all(&B, "BLK 5,#13abc\n", 13);
    CHECK(blk_begins == 0 && scpi_error_pop() == SCPI_ERR_DATA_TYPE);

    // the command refuses it (-223): skipped whole, no second error at its LF
    reset_counts();
    blk_refuse = SCPI_ERR_TOO_MUCH_DATA;
    send_all(&B, "BLK #14\n\n\n\n\nECHO? fine\n", 23);
    CHECK(blk_begins == 1 && blk_ends == 0 && ngot == 1 && strcmp(got[0], "fine\n") == 0);
    CHECK(scpi_error_pop() == SCPI_ERR_TOO_MUCH_DATA && scpi_error_pop() == 0);

    // a '#' in quotes, or before a letter, is text
    reset_counts();
    send_all(&B, "ECHO? \"#12\"\nECHO? #H1F\n", 23);
    CHECK(ngot == 2 && strcmp(got[0], "\"#12\"\n") == 0 && strcmp(got[1], "#H1F\n") == 0 && blk_begins == 0);

    // 3 s without a byte cuts a block short (-161) and empties the buffer; a moving one is not cut
    reset_counts();
    send_all(&B, "BLK #15ab", 9);
    CHECK(blk_begins == 1 && !chan_idle(&B, 1000));
    CHECK(!chan_idle(&B, 3999));
    CHECK(chan_idle(&B, 4000) && blk_aborts == 1 && scpi_error_pop() == CHAN_ERR_BLOCK);
    CHECK(!chan_idle(&B, 9000));
    send_all(&B, "ECHO? z\n", 8);
    CHECK(ngot == 1 && strcmp(got[0], "z\n") == 0);
    reset_counts();
    send_all(&B, "BLK #15a", 8);
    CHECK(!chan_idle(&B, 10000));
    send_all(&B, "b", 1);
    CHECK(!chan_idle(&B, 12000) && !chan_idle(&B, 14999));
    send_all(&B, "cde\n", 4);
    CHECK(!chan_idle(&B, 20000) && blk_ends == 1 && blk_aborts == 0);

    // a bus reset mid-block cuts it short
    reset_counts();
    send_all(&A, "BLK #15ab", 9);
    chan_reset(&A);
    CHECK(blk_aborts == 1);
    send_all(&A, "ECHO? clean\n", 12);
    CHECK(ngot == 1 && strcmp(got[0], "clean\n") == 0);
    chan_block_cmd(NULL);
}

int main(void) {
    scpi_init("SER", "1");
    SCPI_REGISTER(cmds);
    chan_init(&A, bufa, sizeof bufa, 64);
    chan_init(&B, bufb, sizeof bufb, 32);

    // a line in several packets, two lines in one packet, and the other link's line in between
    const char *a = "ECHO? a1\nECHO? a2\nECHO? a-long-line-that-crosses-two-packets-of-sixty-four-bytes-abcdefghij\n";
    const char *b = "ECHO? b1\n";
    size_t da = feed(&A, a, strlen(a));  // stops at the packet with a line end: the host waits (NAK) until they have run
    CHECK(da < strlen(a) && A.ready);
    CHECK(feed(&B, b, strlen(b)) == strlen(b));
    drain();
    feed(&A, a + da, strlen(a) - da);
    drain();
    CHECK(ngot == 4);
    CHECK(who[0] == 0 && strcmp(got[0], "a1\n") == 0);  // nobody is favoured: A first, then B, then A again
    CHECK(who[1] == 1 && strcmp(got[1], "b1\n") == 0);
    CHECK(who[2] == 0 && strcmp(got[2], "a2\n") == 0);
    CHECK(who[3] == 0 && strncmp(got[3], "a-long-line-that-crosses", 23) == 0);
    CHECK(rearms[0] >= 1 && rearms[1] == 1 && !A.ready && !B.ready);

    // each link answers its own *IDN? text on its own side, whatever the other is doing
    ngot = 0;
    feed(&B, "ECHO? from-b\n", 13);
    feed(&A, "ECHO? from-a\n", 13);
    drain();
    CHECK(ngot == 2 && who[0] == 0 && who[1] == 1 && strstr(got[0], "from-a") && strstr(got[1], "from-b"));

    // a line without its end and then its end, across packets and across replies
    ngot = 0;
    feed(&B, "ECHO? split-", 12);
    drain();
    CHECK(ngot == 0 && !B.ready);
    feed(&B, "line\nECHO? next\n", 16);
    drain();
    CHECK(ngot == 2 && strcmp(got[0], "split-line\n") == 0 && strcmp(got[1], "next\n") == 0);

    // an over-long line (no end in 300 bytes) is dropped whole, the error is queued, the next line runs
    ngot = 0;
    (void)scpi_error_pop();
    char longline[400];
    memset(longline, 'x', 300);
    memcpy(longline + 300, "\nECHO? ok\n", 11);
    size_t sent = 0;
    for (unsigned guard = 0; guard < 20 && sent < 310; guard++) {  // the host keeps sending while the endpoint is armed
        sent += feed(&B, longline + sent, 310 - sent);
        drain();
    }
    drain();
    CHECK(ngot == 1 && strcmp(got[0], "ok\n") == 0);
    CHECK(scpi_error_pop() == SCPI_ERR_INPUT_OVERRUN);

    // a reset forgets half a line
    feed(&A, "ECHO? gone", 10);
    chan_reset(&A);
    ngot = 0;
    feed(&A, "ECHO? fresh\n", 12);
    drain();
    CHECK(ngot == 1 && strcmp(got[0], "fresh\n") == 0);

    blocks();
    printf(fails ? "test_scpi_chan: %d failures\n" : "test_scpi_chan: all passed\n", fails);
    return fails ? 1 : 0;
}
