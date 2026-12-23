// dataflash.c and dataflash_policy.c on the fake chip: the JEDEC gate, the superblock, program and erase with status
// polling, the write policy over every sector, no stray command, no command while busy, timeouts.
#include <stdio.h>
#include <string.h>

#include "crc32.h"
#include "dataflash.h"
#include "dataflash_policy.h"
#include "fake_dataflash.h"

static int fails;
#define CHECK(c)                                              \
    do {                                                      \
        if (!(c)) {                                           \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                          \
        }                                                     \
    } while (0)

static void fresh(void) {
    fd_reset();
    df_init(&fd_bus);
}

static void open_blank(void) {
    fresh();
    CHECK(df_open() == DF_READY);
    const struct df_info *i = df_info();
    CHECK(i->jedec[0] == 0xC8 && i->jedec[1] == 0x40 && i->jedec[2] == 0x17);
    // the superblock: magic "OSDF", version 1, the region table, FAT state 0, CRC-32 of the first 60 bytes
    const uint8_t *sb = fd_mem + DF_SUPER_BASE;
    CHECK(memcmp(sb, "OSDF", 4) == 0 && sb[4] == 1);
    uint32_t crc = crc32(0, sb, 60);
    CHECK(sb[60] == (uint8_t)crc && sb[63] == (uint8_t)(crc >> 24));
    CHECK(sb[28] == 0 && sb[29] == 0);  // stock's volume untouched
    CHECK(i->progs == 1 && i->erases == 0 && i->errors == 0);
    CHECK(fd_clean());
    // the rest of the sector and the ring stay blank
    for (uint32_t a = DF_SUPER_BASE + 64; a < DF_RAW_BASE + DF_RAW_SIZE; a++) CHECK(fd_mem[a] == 0xFF);

    // a second boot finds it and writes nothing
    df_init(&fd_bus);
    unsigned long progs = fd.progs, erases = fd.erases;
    CHECK(df_open() == DF_READY && fd.progs == progs && fd.erases == erases);
    CHECK(fd_clean());
}

static void gate(void) {
    fresh();
    fd.id[0] = fd.id[1] = fd.id[2] = 0xFF;  // nothing on the bus
    CHECK(df_open() == DF_ABSENT);
    uint8_t b = 0;
    CHECK(!df_program(DF_RING_BASE, &b, 1) && !df_erase(DF_RING_BASE) && !df_erase_start(DF_RING_BASE));
    CHECK(fd.progs == 0 && fd.erases == 0);

    fresh();
    fd.id[0] = fd.id[1] = fd.id[2] = 0x00;
    CHECK(df_open() == DF_ABSENT);

    fresh();
    fd.id[0] = 0xEF, fd.id[1] = 0x40, fd.id[2] = 0x17;  // Winbond 64 Mbit: never seen in these scopes
    CHECK(df_open() == DF_WRONG_ID);
    CHECK(!df_program(DF_RING_BASE, &b, 1));
    CHECK(fd.progs == 0 && fd.erases == 0);
    df_status();
    CHECK(!fd.cmd_seen[0x35]);

    fresh();
    fd.id[0] = 0xC2, fd.id[1] = 0x20, fd.id[2] = 0x17;  // Macronix 64 Mbit: taken as ours, and never sent 35h
    CHECK(df_open() == DF_READY && fd.progs == 1);
    CHECK(df_program(DF_RING_BASE, &b, 1) && df_erase(DF_RING_BASE));
    df_status();
    CHECK(!fd.cmd_seen[0x35] && fd_clean());

    fresh();
    fd.id[2] = 0x16;  // right maker, other size
    CHECK(df_open() == DF_WRONG_ID && fd.progs == 0);
}

static void region_not_ours(void) {
    fresh();  // a byte in the ring: a chip another firmware has used
    fd_poke(DF_RING_BASE + 0x2345, 0x12);
    CHECK(df_open() == DF_NOT_OURS && fd.progs == 0 && fd.erases == 0);
    uint8_t b = 0;
    CHECK(!df_program(DF_RING_BASE + 0x100, &b, 1) && fd.progs == 0);  // after a refusal nothing is written at all

    fresh();  // foreign data deeper in the superblock sector
    fd_poke(DF_SUPER_BASE + 0x800, 0x00);
    CHECK(df_open() == DF_NOT_OURS && fd.progs == 0 && fd.erases == 0);

    fresh();  // a superblock with a bit gone: torn, and repaired as the region is blank
    CHECK(df_open() == DF_READY);
    fd_poke(DF_SUPER_BASE + 10, fd_mem[DF_SUPER_BASE + 10] & 0xEF);  // the CRC fails now
    df_init(&fd_bus);
    CHECK(df_open() == DF_READY);  // torn head, blank body and ring: repaired
    CHECK(fd.erases == 1);
}

static void torn_superblock(void) {
    for (int bit = 0; bit < 3; bit++) {
        fresh();
        CHECK(df_open() == DF_READY);
        fd_poke(DF_SUPER_BASE + 10, fd_mem[DF_SUPER_BASE + 10] & (uint8_t)~(0x10U << bit));  // raw base's third byte (0x70)  // a bit gone in the head
        df_init(&fd_bus);
        unsigned long erases = fd.erases;
        CHECK(df_open() == DF_READY && fd.erases == erases + 1);  // erased once and written again
        CHECK(memcmp(fd_mem + DF_SUPER_BASE, "OSDF", 4) == 0);
        CHECK(fd_clean());
    }
}

static void read_only(void) {
    fresh();
    fd.protect = true;  // block protect set: the program is ignored and the read-back catches it
    CHECK(df_open() == DF_READ_ONLY);
    CHECK(df_info()->errors >= 1);
    uint8_t b = 0;
    CHECK(!df_program(DF_RING_BASE, &b, 1));
    CHECK(fd_clean());
}

static void leftover_busy(void) {
    fresh();
    fd.busy_until_ns = 600000000ULL;  // an erase from before the reset still running (0.6 s)
    CHECK(df_open() == DF_READY && fd.violations == 0);
    CHECK(fd.now_ns >= 600000000ULL);
    fresh();
    fd.busy_until_ns = 1000000000000ULL;  // stuck for good
    CHECK(df_open() == DF_FAULT);
    CHECK(fd.now_ns < 3000000000ULL);  // gave up after about 1.5 s
}

// Programs are split at 256-byte pages, compared, timed and polled; reads wait for a running erase
static void program_erase(void) {
    open_blank();
    uint8_t d[600], r[600];
    for (unsigned i = 0; i < sizeof d; i++) d[i] = (uint8_t)(i * 7U + 1U);
    uint32_t a = DF_RING_BASE + 0xF0;  // crosses 0x100 and 0x200 boundaries
    unsigned long progs = fd.progs;
    CHECK(df_program(a, d, sizeof d));
    CHECK(fd.progs == progs + 4);  // 16, 256, 256 and 72 bytes: four page programs
    df_read(a, r, sizeof r);
    CHECK(memcmp(d, r, sizeof d) == 0);
    CHECK(df_info()->last_prog_us >= 700 && df_info()->last_prog_us < 800 && fd.polls > 0 && fd.feeds > 0);
    // programming over a programmed byte that would need a 0 -> 1 fails its compare
    uint8_t one = 0xFF;
    CHECK(!df_program(a, &one, 1));
    CHECK(df_info()->errors == 1);
    // erase waits and compares
    CHECK(df_erase(DF_RING_BASE));
    df_read(DF_RING_BASE, r, 64);
    for (int i = 0; i < 64; i++) CHECK(r[i] == 0xFF);
    CHECK(df_info()->last_erase_us >= 44990 && df_info()->last_erase_us < 45100);
    // an asynchronous erase: the call returns, busy shows, a read waits without a command sent while busy
    CHECK(df_program(DF_RING_BASE, d, 16));
    unsigned long polls = fd.polls;
    CHECK(df_erase_start(DF_RING_BASE) && df_busy());
    CHECK(fd.polls > polls);
    df_read(DF_RING_BASE, r, 16);
    for (int i = 0; i < 16; i++) CHECK(r[i] == 0xFF);
    CHECK(!df_busy() && fd.violations == 0);
    // a refused WREN (a stuck chip) is an error, not a hang
    CHECK(fd_clean());
}

static void stuck_erase(void) {
    open_blank();
    fd.erase_us = 10000000;  // 10 s: far beyond the datasheet's 800 ms
    CHECK(df_erase_start(DF_RING_BASE));
    unsigned e = df_info()->errors;
    while (df_busy()) {
    }
    CHECK(df_info()->errors == e + 1);
    CHECK(fd.now_ns > 2000000000ULL && fd.now_ns < 2500000000ULL);  // abandoned at 2 s
}

// The policy: of the 2048 sectors exactly the 144 of the decode logs, the superblock, the 16 ring sectors, the test sector, the 210 screenshot sectors, the 8
// reference sectors, the 1175 of the meter logs and the 105 of the waveform records
static void policy(void) {
    unsigned wr = 0, er = 0;
    for (uint32_t s = 0; s < DF_SIZE / DF_SECTOR; s++) {
        uint32_t a = s * DF_SECTOR;
        bool in = (a >= DF_SUPER_BASE && a < DF_RING_END) || a == DF_TEST_BASE || (a >= DF_SHOT_BASE && a < DF_SHOT_END) || (a >= DF_REF_BASE && a < DF_REF_END) ||
                  (a >= DF_MLOG_BASE && a < DF_MLOG_END) || (a >= DF_DLOG_BASE && a < DF_DLOG_END) || (a >= DF_WAVE_BASE && a < DF_WAVE_END) ||
                  (a >= DF_GW_BASE && a < DF_GW_END);
        CHECK(dataflash_policy_write(a, 1) == in);
        CHECK(dataflash_policy_write(a + DF_SECTOR - 1U, 1) == in);
        CHECK(dataflash_policy_erase(a) == in);
        CHECK(!dataflash_policy_erase(a + 0x100U) && !dataflash_policy_erase(a + 1U));
        wr += dataflash_policy_write(a, 1);
        er += dataflash_policy_erase(a);
    }
    CHECK(wr == 18 + 210 + 8 + 1031 + 105 + 144 + 197 && er == 18 + 210 + 8 + 1031 + 105 + 144 + 197);
    CHECK(DF_REF_BASE == DF_SHOT_END && DF_REF_END == 0x7EC000U && DF_REF_END <= DF_RAW_BASE + DF_RAW_SIZE);
    CHECK(DF_SHOT_END == 0x7E4000U && DF_SHOT_END <= DF_RAW_BASE + DF_RAW_SIZE && DF_SHOT_BASE == 0x712000U);
    CHECK(!dataflash_policy_write(DF_SUPER_BASE, 0));
    CHECK(!dataflash_policy_write(DF_RAW_BASE - 1U, 2));       // starts in stock's volume
    CHECK(!dataflash_policy_write(DF_RING_END - 1U, 2));       // runs from the ring into the test sector: one range at a time
    CHECK(dataflash_policy_write(DF_TEST_BASE, DF_SECTOR) && !dataflash_policy_write(DF_TEST_BASE, DF_SECTOR + 1U));
    CHECK(dataflash_policy_write(DF_TEST_END, 1) && dataflash_policy_erase(DF_TEST_END) && !dataflash_policy_erase(DF_TEST_END - DF_SECTOR + 0x100U));
    CHECK(!dataflash_policy_write(DF_REF_END, 1) && !dataflash_policy_erase(DF_REF_END) && dataflash_policy_write(DF_REF_END - 1U, 1));
    CHECK(!dataflash_policy_write(DF_SHOT_END - 1U, 2));  // from the last screenshot slot into the references
    CHECK(!dataflash_policy_write(DF_TEST_END - 1U, 2));  // from the test sector into the first slot
    CHECK(dataflash_policy_write(DF_RING_END - 1U, 1));
    CHECK(!dataflash_policy_write(0xFFFFFFFFU, 1) && !dataflash_policy_write(0x700000U, 0x20000U));
    CHECK(DF_DLOG_END == DF_WAVE_BASE && DF_WAVE_END == 0x700000U && DF_WAVE_END == DF_RAW_BASE && DF_MLOG_BASE == 0x200000U);
    CHECK(!dataflash_policy_write(DF_MLOG_BASE - 1U, 1) && !dataflash_policy_erase(DF_MLOG_BASE - DF_SECTOR));
    CHECK(DF_GW_BASE == 0x100000U && DF_GW_END == 0x1C5000U && !dataflash_policy_write(DF_GW_BASE - 1U, 2));  // never below
    CHECK(dataflash_policy_write(DF_GW_END - 1U, 1) && !dataflash_policy_write(DF_GW_END - 1U, 2) && !dataflash_policy_erase(DF_GW_END));
    CHECK(DF_DLOG_BASE == DF_MLOG_END && DF_DLOG_END == DF_WAVE_BASE && DF_DLOG_BASE % DF_SECTOR == 0);
    CHECK(!dataflash_policy_write(DF_DLOG_END - 1U, 2));  // from the decode logs into the waveform records
    CHECK(!dataflash_policy_write(DF_MLOG_END - 1U, 2));  // from the meter log into the waveform records
    CHECK(!dataflash_policy_write(DF_WAVE_END - 1U, 2) && dataflash_policy_write(DF_WAVE_END - 1U, 1));  // into the superblock

    // through the driver on the chip: every sector and a few hundred random addresses, nothing leaks
    open_blank();
    uint8_t b = 0x55;
    unsigned long before = fd.progs + fd.erases;
    for (uint32_t s = 0; s < DF_SIZE / DF_SECTOR; s++) {
        uint32_t a = s * DF_SECTOR;
        if ((a >= DF_SUPER_BASE && a < DF_RING_END) || a == DF_TEST_BASE || (a >= DF_SHOT_BASE && a < DF_SHOT_END) || (a >= DF_REF_BASE && a < DF_REF_END) ||
                  (a >= DF_MLOG_BASE && a < DF_MLOG_END) || (a >= DF_DLOG_BASE && a < DF_DLOG_END) || (a >= DF_WAVE_BASE && a < DF_WAVE_END) ||
                  (a >= DF_GW_BASE && a < DF_GW_END)) continue;
        CHECK(!df_program(a, &b, 1) && !df_erase(a) && !df_erase_start(a));
    }
    CHECK(fd.progs + fd.erases == before && fd_clean());
    CHECK(df_info()->refused >= 3U * (2048U - 18U - 210U - 8U - 1031U - 105U - 144U - 197U));
}

int main(void) {
    open_blank();
    gate();
    region_not_ours();
    torn_superblock();
    read_only();
    leftover_busy();
    program_erase();
    stuck_erase();
    policy();
    printf("%s\n", fails ? "dataflash: FAILED" : "dataflash: OK");
    return fails != 0;
}
