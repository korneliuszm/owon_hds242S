// msc.c as a host drives it: command blocks in, packets out, status words. A fake medium of 100 sectors whose bytes depend
// on the sector number; data, residues, stalls, sense data, the medium going away and coming back, and a host that stops.
#include <stdio.h>
#include <string.h>

#include "msc.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static uint8_t buf[MSC_BUF];
static enum msc_media media = MSC_READY;
static unsigned ejects, loads;
static uint32_t bad_lba = 0xFFFFFFFFU;
static unsigned sectors = 100;

static enum msc_media op_media(void *c) {
    (void)c;
    enum msc_media m = media;
    if (media == MSC_CHANGED) media = MSC_READY;
    return m;
}
static uint32_t op_sectors(void *c) {
    (void)c;
    return sectors;
}
static uint8_t byte_of(uint32_t lba, unsigned i) { return (uint8_t)(lba * 37U + i * 11U + (i >> 8)); }
static bool op_read(void *c, uint32_t lba, uint8_t *dst) {
    (void)c;
    if (lba == bad_lba) return false;
    for (unsigned i = 0; i < MSC_SECTOR; i++) dst[i] = byte_of(lba, i);
    return true;
}
static void op_eject(void *c, bool load) {
    (void)c;
    if (load) loads++;
    else ejects++;
}
static const struct msc_ops ops = {op_media, op_sectors, op_read, op_eject, NULL};

static uint32_t now_ms = 1000;

struct result {
    uint8_t data[70000];
    uint32_t n;
    bool csw;
    uint32_t residue;
    uint8_t status;
    uint32_t tag;
};
static struct result R;

// Sends one command block and runs the device until its status word is out (or it gives up: no csw)
static void command(const uint8_t *cb, unsigned cblen, uint32_t host_len, bool in, uint32_t tag) {
    uint8_t cbw[31] = {'U', 'S', 'B', 'C'};
    cbw[4] = (uint8_t)tag;
    cbw[5] = (uint8_t)(tag >> 8);
    for (int i = 0; i < 4; i++) cbw[8 + i] = (uint8_t)(host_len >> (8 * i));
    cbw[12] = in ? 0x80 : 0;
    cbw[14] = (uint8_t)cblen;
    memcpy(cbw + 15, cb, cblen);
    memset(&R, 0, sizeof R);
    CHECK(msc_wants_out());
    msc_out(cbw, 31);
    for (unsigned guard = 0; guard < 100000 && !R.csw; guard++) {
        now_ms++;
        msc_poll(now_ms, true);
        uint8_t pkt[64];
        int n;
        while ((n = msc_in(pkt)) >= 0) {
            if (n == 13 && pkt[0] == 'U' && pkt[1] == 'S' && pkt[2] == 'B' && pkt[3] == 'S') {
                R.csw = true;
                R.tag = pkt[4] | (uint32_t)pkt[5] << 8;
                R.residue = pkt[8] | (uint32_t)pkt[9] << 8 | (uint32_t)pkt[10] << 16 | (uint32_t)pkt[11] << 24;
                R.status = pkt[12];
            } else {
                CHECK(n <= 64 && R.n + (unsigned)n <= sizeof R.data);
                memcpy(R.data + R.n, pkt, (size_t)n);
                R.n += (unsigned)n;
            }
        }
        if (msc_halt_in() && !R.csw) {  // the host clears the stall, then reads the status
            msc_halt_cleared(true);
        }
    }
}

static void sense(uint8_t *k, uint8_t *asc, uint8_t *ascq) {
    uint8_t cb[6] = {0x03, 0, 0, 0, 18, 0};
    command(cb, 6, 18, true, 99);
    CHECK(R.csw && R.status == 0 && R.n == 18 && R.data[0] == 0x70 && R.data[7] == 10);
    *k = R.data[2];
    *asc = R.data[12];
    *ascq = R.data[13];
}

int main(void) {
    msc_init(&ops, buf);
    msc_reset();
    uint8_t k, a, q;

    // INQUIRY, a short allocation, and the page the drive does not have
    uint8_t inq[6] = {0x12, 0, 0, 0, 36, 0};
    command(inq, 6, 36, true, 1);
    CHECK(R.csw && R.status == 0 && R.residue == 0 && R.n == 36 && R.tag == 1 && R.data[0] == 0 && (R.data[1] & 0x80) && R.data[4] == 31);
    CHECK(memcmp(R.data + 8, "OpenOSC ", 8) == 0);
    inq[4] = 5;
    command(inq, 6, 36, true, 2);  // asks for 36, takes 5 offered: short data, stall, residue
    CHECK(R.status == 0 && R.n == 5 && R.residue == 31);
    inq[1] = 1;
    command(inq, 6, 36, true, 3);
    CHECK(R.status == 1 && R.n == 0 && R.residue == 36);
    sense(&k, &a, &q);
    CHECK(k == 5 && a == 0x24 && q == 0);
    sense(&k, &a, &q);
    CHECK(k == 0 && a == 0);

    uint8_t tur[6] = {0};
    command(tur, 6, 0, true, 4);
    CHECK(R.csw && R.status == 0 && R.n == 0 && R.residue == 0);

    // capacity, format capacities and mode sense say the same thing: 100 sectors of 512, write protected
    uint8_t rc[10] = {0x25};
    command(rc, 10, 8, true, 5);
    CHECK(R.status == 0 && R.n == 8 && R.data[3] == 99 && R.data[6] == 2 && R.data[7] == 0);
    uint8_t rfc[10] = {0x23, 0, 0, 0, 0, 0, 0, 0, 12, 0};
    command(rfc, 10, 12, true, 6);
    CHECK(R.status == 0 && R.n == 12 && R.data[3] == 8 && R.data[7] == 100 && R.data[8] == 2 && R.data[10] == 2);
    uint8_t ms6[6] = {0x1A, 0, 0x3F, 0, 192, 0};
    command(ms6, 6, 192, true, 7);
    CHECK(R.status == 0 && R.n == 4 && R.data[0] == 3 && (R.data[2] & 0x80));
    uint8_t ms10[10] = {0x5A, 0, 0x3F, 0, 0, 0, 0, 0, 192, 0};
    command(ms10, 10, 192, true, 8);
    CHECK(R.n == 8 && (R.data[3] & 0x80));
    uint8_t prev[6] = {0x1E, 0, 0, 0, 1, 0};
    command(prev, 6, 0, false, 9);
    CHECK(R.status == 0);

    // READ(10): one sector, several, all, past the end, none
    for (unsigned n = 1; n <= 100; n += (n < 8 ? 1 : 23)) {
        uint32_t lba = 100 - n;
        uint8_t rd[10] = {0x28, 0, 0, 0, 0, (uint8_t)lba, 0, (uint8_t)(n >> 8), (uint8_t)n, 0};
        command(rd, 10, n * 512, true, 10);
        CHECK(R.csw && R.status == 0 && R.residue == 0 && R.n == n * 512);
        for (uint32_t i = 0; i < R.n; i += 97) {
            if (R.data[i] != byte_of(lba + i / 512, i % 512)) {
                CHECK(0 && "read data");
                break;
            }
        }
    }
    uint8_t rd2[10] = {0x28, 0, 0, 0, 0, 99, 0, 0, 2, 0};  // one past the end
    command(rd2, 10, 1024, true, 11);
    CHECK(R.status == 1 && R.n == 0 && R.residue == 1024);
    sense(&k, &a, &q);
    CHECK(k == 5 && a == 0x21);
    uint8_t rd0[10] = {0x28, 0, 0, 0, 0, 5, 0, 0, 0, 0};  // none
    command(rd0, 10, 0, true, 12);
    CHECK(R.status == 0 && R.n == 0);
    uint8_t rd6[6] = {0x08, 0, 0, 3, 2, 0};
    command(rd6, 6, 1024, true, 13);
    CHECK(R.status == 0 && R.n == 1024 && R.data[0] == byte_of(3, 0) && R.data[512] == byte_of(4, 0));

    // the host asks for more or less than the command has
    uint8_t rd3[10] = {0x28, 0, 0, 0, 0, 10, 0, 0, 2, 0};
    command(rd3, 10, 2048, true, 14);  // more: the data, then a stall, residue 1024
    CHECK(R.status == 0 && R.n == 1024 && R.residue == 1024);
    command(rd3, 10, 700, true, 15);  // less: that much, then a phase error
    CHECK(R.status == 2 && R.n == 700 && R.residue == 0);
    command(rd3, 10, 0, true, 16);  // none expected: a phase error
    CHECK(R.status == 2 && R.n == 0);

    // a read that fails half way: the sector before it was given, the pipe stalls, medium error
    bad_lba = 12;
    uint8_t rd4[10] = {0x28, 0, 0, 0, 0, 10, 0, 0, 4, 0};
    command(rd4, 10, 2048, true, 17);
    CHECK(R.status == 1 && R.n == 1024 && R.residue == 1024);
    sense(&k, &a, &q);
    CHECK(k == 3 && a == 0x11);
    bad_lba = 0xFFFFFFFFU;

    // writes: refused as protected, the output pipe stalls when data was to follow
    uint8_t wr[10] = {0x2A, 0, 0, 0, 0, 5, 0, 0, 1, 0};
    command(wr, 10, 512, false, 18);
    CHECK(R.status == 1 && R.residue == 512 && msc_halt_out() && !msc_wants_out());
    msc_halt_cleared(false);
    CHECK(!msc_halt_out() && msc_wants_out());
    sense(&k, &a, &q);
    CHECK(k == 7 && a == 0x27);
    command(wr, 10, 0, false, 19);
    CHECK(R.status == 1);

    // other operation codes, and a bad block
    uint8_t fmt[6] = {0x04, 0, 0, 0, 0, 0};
    command(fmt, 6, 0, false, 20);
    CHECK(R.status == 1);
    sense(&k, &a, &q);
    CHECK(k == 5 && a == 0x20);

    // the medium goes away: not ready, then back changed: one attention, then ready
    media = MSC_ABSENT;
    command(tur, 6, 0, true, 21);
    CHECK(R.status == 1);
    sense(&k, &a, &q);
    CHECK(k == 2 && a == 0x3A);
    command(rc, 10, 8, true, 22);
    CHECK(R.status == 1 && R.n == 0);
    media = MSC_CHANGED;
    command(tur, 6, 0, true, 23);
    CHECK(R.status == 1);
    sense(&k, &a, &q);
    CHECK(k == 6 && a == 0x28);
    command(tur, 6, 0, true, 24);
    CHECK(R.status == 0);
    inq[1] = 0;
    command(inq, 6, 36, true, 25);  // INQUIRY works whatever the medium does
    media = MSC_ABSENT;
    command(inq, 6, 36, true, 26);
    CHECK(R.status == 0 && R.n == 5);
    media = MSC_READY;

    // eject and load
    uint8_t ss[6] = {0x1B, 0, 0, 0, 2, 0};
    command(ss, 6, 0, false, 27);
    ss[4] = 3;
    command(ss, 6, 0, false, 28);
    CHECK(R.status == 0 && ejects == 1 && loads == 1);

    // a block that is not one: the pipes stall until reset recovery
    {
        uint8_t cbw[31] = {'U', 'S', 'B', 'X'};
        msc_out(cbw, 31);
        msc_poll(now_ms += 1, true);
        CHECK(msc_halt_in() && msc_halt_out() && !msc_wants_out());
        msc_reset();
        msc_halt_cleared(true);
        msc_halt_cleared(false);
        CHECK(msc_wants_out());
        command(tur, 6, 0, true, 29);
        CHECK(R.csw && R.status == 0);
        uint8_t shortb[20] = {'U', 'S', 'B', 'C'};
        msc_out(shortb, 20);
        CHECK(msc_halt_in() && msc_halt_out());
        msc_reset();
        msc_halt_cleared(true);
        msc_halt_cleared(false);
    }

    // a host that stops reading a transfer: dropped after 3 s, the buffer is free and a new block is taken
    {
        uint8_t rd5[10] = {0x28, 0, 0, 0, 0, 0, 0, 0, 8, 0};
        uint8_t cbw[31] = {'U', 'S', 'B', 'C', 1, 0, 0, 0, 0, 16, 0, 0, 0x80, 0, 10};
        memcpy(cbw + 15, rd5, 10);
        msc_out(cbw, 31);
        msc_poll(now_ms += 1, true);
        CHECK(msc_busy());
        for (int i = 0; i < 40; i++) msc_poll(now_ms += 100, true);
        CHECK(!msc_busy() && msc_wants_out());
    }

    // a command block waits while the shared buffer is somebody else's
    {
        uint8_t cbw[31] = {'U', 'S', 'B', 'C', 5, 0, 0, 0, 0, 0, 0, 0, 0x80, 0, 6};
        msc_out(cbw, 31);
        msc_poll(now_ms += 1, false);
        CHECK(msc_busy() && !msc_in_ready());
        msc_poll(now_ms += 1, true);
        uint8_t pkt[64];
        CHECK(msc_in(pkt) == 13);
        CHECK(!msc_busy());
    }

    printf(fails ? "test_msc: %d failures\n" : "test_msc: all passed\n", fails);
    return fails ? 1 : 0;
}
