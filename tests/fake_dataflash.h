// A fake GD25Q64E on the data flash driver's bus (dataflash.h), for the host tests. It decodes the commands bit-exact at
// byte level and has the real chip's rules: a program only clears bits and wraps inside its 256-byte page, an erase
// sets a 4 KB sector to FF, both need WREN and make the chip busy (only the status reads answer meanwhile), and time
// advances 533 ns a byte. A power cut can land on any step (a programmed byte, a 256-byte chunk of an erase): the op in
// progress is left torn (some bits of one byte, or random bytes and chunks), and afterwards the chip answers zeros
// until fd_power_cycle(). It also notes every command sent, every command sent while busy and every write outside
// our region, which the tests require to be none.
#ifndef FAKE_DATAFLASH_H
#define FAKE_DATAFLASH_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "dataflash.h"

#ifndef FD_BYTE_NS
#define FD_BYTE_NS 533
#endif
#define FD_SIZE 0x800000U
#define FD_STOCK_END 0x16F000U  // stock's FAT volume is non-blank up to here, as in the backup

static uint8_t fd_mem[FD_SIZE];
static uint8_t fd_dirty[FD_SIZE / DF_SECTOR];
static bool fd_filled;

static struct {
    uint8_t id[3];
    bool protect;                 // block protect: program and erase are not executed
    uint32_t prog_us, erase_us;   // busy times
    uint64_t now_ns, busy_until_ns;
    bool wel, cut;
    long budget;                  // steps left before the power cut; -1 none
    int tear;                     // 0 sequential (bytes before the cut done, one torn), 1 scatter (random bytes and chunks)
    unsigned seed;
    long corrupt_prog;            // the Nth program (1-based) gets one bit flipped after it: a chip that lies; 0 none
    // what happened
    unsigned long steps, progs, erases;
    unsigned violations, feeds, polls, stray, low_touched, shot_touched, ref_touched, mlog_touched, wave_touched, dlog_touched, gw_touched;
    unsigned erase_count[FD_SIZE / DF_SECTOR];  // finished erases per sector
    bool cmd_seen[256];
    // the command in progress
    bool active;
    uint8_t cmd;
    int nbytes;
    uint32_t addr;
    uint8_t buf[256];
    int len;
} fd;

static inline unsigned fd_rnd(void) {
    fd.seed = fd.seed * 1103515245U + 12345U;
    return fd.seed >> 16;
}

static inline uint8_t fd_stock_byte(uint32_t a) { return (uint8_t)((a * 2654435761U) >> 24) | 0x01U; }  // never FF

static inline void fd_restore(uint32_t sector) {
    uint32_t a = sector * DF_SECTOR;
    for (uint32_t i = 0; i < DF_SECTOR; i++) fd_mem[a + i] = a + i < FD_STOCK_END ? fd_stock_byte(a + i) : 0xFFU;
    fd_dirty[sector] = 0;
}

static inline void fd_mark(uint32_t a) {
    fd_dirty[a / DF_SECTOR] = 1;
    if (a >= DF_DLOG_BASE && a < DF_DLOG_END) fd.dlog_touched++;
    else if (a >= DF_MLOG_BASE && a < DF_MLOG_END) fd.mlog_touched++;
    else if (a >= DF_WAVE_BASE && a < DF_WAVE_END) fd.wave_touched++;
    else if (a >= DF_GW_BASE && a < DF_GW_END) fd.gw_touched++;
    else if (a < DF_RAW_BASE) fd.low_touched++;
    else if (a >= DF_SHOT_BASE && a < DF_SHOT_END) fd.shot_touched++;
    else if (a >= DF_REF_BASE && a < DF_REF_END) fd.ref_touched++;
    else if (a >= DF_TEST_END) fd.stray++;
}

static inline void fd_volatile(void) {
    fd.wel = fd.cut = fd.active = false;
    fd.busy_until_ns = 0;
    fd.budget = -1;
}

// Test pokes into the memory: remembered, so that fd_reset puts the sector back
static inline void fd_poke(uint32_t a, uint8_t v) {
    fd_mem[a] = v;
    fd_dirty[a / DF_SECTOR] = 1;
}

// A chip with stock's volume, our region blank, JEDEC C8 40 17 and the observations cleared
static inline void fd_reset(void) {
    if (!fd_filled) {
        for (uint32_t s = 0; s < FD_SIZE / DF_SECTOR; s++) fd_restore(s);
        fd_filled = true;
    }
    for (uint32_t s = 0; s < FD_SIZE / DF_SECTOR; s++) {
        if (fd_dirty[s]) fd_restore(s);
    }
    unsigned seed = fd.seed ? fd.seed : 1U;
    memset(&fd, 0, sizeof fd);
    fd.seed = seed;
    fd.id[0] = 0xC8, fd.id[1] = 0x40, fd.id[2] = 0x17;
    fd.prog_us = 700;
    fd.erase_us = 45000;
    fd.budget = -1;
}

// A FAT volume as stock's, made here: partition at 0x3F000 to the chip's end, two FATs, 512 root entries and two clusters
// in use. BPS 4096 and SPC 1: stock's own, FAT12 of 1985 sectors. The FAT's type follows from the cluster count
static struct { uint32_t fat, data, cluster, n; bool fat16; } fd_vol;
static inline void fd_poke_n(uint32_t a, uint32_t v, int n) {
    for (int i = 0; i < n; i++) fd_poke(a + (uint32_t)i, (uint8_t)(v >> (8 * i)));
}
static inline void fd_fat_set(uint32_t c, uint32_t v) {
    uint32_t a = fd_vol.fat + (fd_vol.fat16 ? 2U * c : c + c / 2U), old = fd_mem[a] | (uint32_t)fd_mem[a + 1U] << 8;
    fd_poke_n(a, fd_vol.fat16 ? v & 0xFFFFU : c & 1U ? (old & 0xFU) | v << 4 : (old & 0xF000U) | (v & 0xFFFU), 2);
}
static inline uint32_t fd_cluster_at(uint32_t addr) { return 2U + (addr - fd_vol.data) / fd_vol.cluster; }
static inline void fd_stock_volume(uint32_t bps, uint32_t spc) {
    const uint32_t base = 0x3F000U;
    uint32_t total = (FD_SIZE - base) / bps, root = (512U * 32U + bps - 1U) / bps, fat_len = 1U;
    for (;; fat_len++) {  // until the FAT holds its clusters
        fd_vol.n = (total - 1U - 2U * fat_len - root) / spc;
        fd_vol.fat16 = fd_vol.n >= 4085U;
        if ((fd_vol.n + 2U) * (fd_vol.fat16 ? 4U : 3U) <= fat_len * bps * 2U) break;
    }
    fd_vol.fat = base + bps;
    fd_vol.data = base + (1U + 2U * fat_len + root) * bps;
    fd_vol.cluster = spc * bps;
    for (uint32_t i = 0; i < DF_SECTOR; i++) fd_poke(i, 0), fd_poke(base + i, 0);
    for (uint32_t i = base + bps; i < fd_vol.data; i++) fd_poke(i, 0);
    fd_poke_n(446U + 4U, 1, 1);
    fd_poke_n(446U + 8U, base / DF_SECTOR, 4);
    fd_poke_n(510U, 0xAA55U, 2);
    fd_poke_n(base + 11U, bps, 2);
    fd_poke_n(base + 13U, spc, 1);
    fd_poke_n(base + 14U, 1, 2);
    fd_poke_n(base + 16U, 2, 1);
    fd_poke_n(base + 17U, 512, 2);
    fd_poke_n(base + 19U, total, 2);
    fd_poke_n(base + 22U, fat_len, 2);
    fd_poke_n(base + 54U, 0x544146U, 3);  // "FAT"
    fd_poke_n(base + 510U, 0xAA55U, 2);
    fd_fat_set(0, 0xFFF8U);
    fd_fat_set(1, 0xFFFFU);
    fd_fat_set(2, 0xFFFFU);  // SYSTEM
    fd_fat_set(3, 0xFFFFU);  // its file
}

// Power returns: the memory stays, everything volatile is forgotten
static inline void fd_power_cycle(void) { fd_volatile(); }

static inline bool fd_step(void) {
    if (fd.cut) return false;
    if (fd.budget == 0) {
        fd.cut = true;
        return false;
    }
    if (fd.budget > 0) fd.budget--;
    fd.steps++;
    return true;
}

static inline void fd_tear_byte(uint32_t a, uint8_t v) {  // some of the bits a program would clear
    uint8_t clear = fd_mem[a] & (uint8_t)~v;
    fd_mem[a] &= (uint8_t)~(clear & (uint8_t)fd_rnd());
    fd_mark(a);
}

static inline void fd_program_op(uint32_t addr, const uint8_t *d, int n) {
    uint32_t page = addr & ~(DF_PAGE - 1U), off = addr & (DF_PAGE - 1U);
    fd.progs++;
    for (int i = 0; i < n; i++) {
        uint32_t a = page + ((off + (uint32_t)i) & (DF_PAGE - 1U));
        if (!fd_step()) {
            if (fd.tear == 0) {
                fd_tear_byte(a, d[i]);
            } else {
                for (int j = i; j < n; j++) {
                    uint32_t b = page + ((off + (uint32_t)j) & (DF_PAGE - 1U));
                    unsigned r = fd_rnd() % 3U;
                    if (r == 1U) fd_tear_byte(b, d[j]);
                    else if (r == 2U) {
                        fd_mem[b] &= d[j];
                        fd_mark(b);
                    }
                }
            }
            return;
        }
        fd_mem[a] &= d[i];
        fd_mark(a);
    }
    if (fd.corrupt_prog && (long)fd.progs == fd.corrupt_prog) fd_mem[page + off] ^= 0x10U;
    fd.busy_until_ns = fd.now_ns + (uint64_t)fd.prog_us * 1000U;
}

static inline void fd_erase_chunk(uint32_t a, int how) {  // 0 untouched, 1 partly erased, 2 erased
    for (uint32_t i = 0; i < 256; i++) {
        if (how == 2) fd_mem[a + i] = 0xFF;
        else if (how == 1) fd_mem[a + i] |= (uint8_t)(fd_rnd() & (uint8_t)~fd_mem[a + i]);
    }
    fd_mark(a);
}

static inline void fd_erase_op(uint32_t addr) {
    uint32_t base = addr & ~(DF_SECTOR - 1U);
    fd.erases++;
    for (uint32_t c = 0; c < 16; c++) {
        if (!fd_step()) {
            if (fd.tear == 0) {
                fd_erase_chunk(base + c * 256U, 1);
            } else {
                for (uint32_t j = c; j < 16; j++) fd_erase_chunk(base + j * 256U, (int)(fd_rnd() % 3U));
            }
            return;
        }
        fd_erase_chunk(base + c * 256U, 2);
    }
    fd.erase_count[base / DF_SECTOR]++;
    fd.busy_until_ns = fd.now_ns + (uint64_t)fd.erase_us * 1000U;
}

static inline bool fd_busy_now(void) { return fd.now_ns < fd.busy_until_ns; }

static inline void fd_select(bool on) {
    if (on) {
        fd.active = true;
        fd.nbytes = 0;
        fd.len = 0;
        fd.cmd = 0xFF;
        return;
    }
    if (!fd.active) return;
    fd.active = false;
    if (fd.cut) return;
    if (fd.cmd == 0x06 && fd.nbytes == 1) {
        fd.wel = true;
    } else if (fd.cmd == 0x02 && fd.nbytes >= 5) {
        if (fd.wel && !fd.protect) fd_program_op(fd.addr, fd.buf, fd.len);
        fd.wel = false;
    } else if (fd.cmd == 0x20 && fd.nbytes == 4) {
        if (fd.wel && !fd.protect) fd_erase_op(fd.addr);
        fd.wel = false;
    }
}

static inline uint8_t fd_xfer(uint8_t out) {
    fd.now_ns += FD_BYTE_NS;  // 8 bits at 15 MHz (533), or 267 at the 30 MHz of spi_hw.h
    int n = fd.nbytes++;
    if (fd.cut) return 0x00;
    if (n == 0) {
        fd.cmd = out;
        fd.cmd_seen[out] = true;
        if (fd_busy_now() && out != 0x05 && out != 0x35) {
            fd.violations++;  // the real chip ignores it
            fd.cmd = 0xFF;
        }
        return 0;
    }
    switch (fd.cmd) {
    case 0x9F: return n <= 3 ? fd.id[n - 1] : 0;
    case 0x05:
        fd.polls++;
        return (uint8_t)((fd_busy_now() ? 1U : 0U) | (fd.wel ? 2U : 0U));
    case 0x35: return 0;
    case 0x03:
        if (n <= 3) {
            fd.addr = (fd.addr << 8) | out;
            if (n == 1) fd.addr = out;
            return 0;
        } else {
            uint32_t a = fd.addr++ & (FD_SIZE - 1U);
            return fd_mem[a];
        }
    case 0x02:
    case 0x20:
        if (n == 1) fd.addr = out;
        else if (n <= 3) fd.addr = (fd.addr << 8) | out;
        else if (fd.cmd == 0x02) {
            if (fd.len == 256) {  // more than a page: the last 256 bytes count
                memmove(fd.buf, fd.buf + 1, 255);
                fd.len = 255;
            }
            fd.buf[fd.len++] = out;
        }
        return 0;
    default: return 0;
    }
}

static inline void fd_feed(void) { fd.feeds++; }
static inline uint32_t fd_us(void) { return (uint32_t)(fd.now_ns / 1000U); }

static const struct df_bus fd_bus = {fd_select, fd_xfer, fd_feed, fd_us};

// Only these commands are ever sent: JEDEC, status 1 and 2, read, WREN, page program, sector erase
static inline bool fd_only_known_commands(void) {
    for (int c = 0; c < 256; c++) {
        if (fd.cmd_seen[c] && c != 0x9F && c != 0x05 && c != 0x35 && c != 0x03 && c != 0x06 && c != 0x02 && c != 0x20) {
            return false;
        }
    }
    return true;
}

// Nothing outside the superblock, the ring, the test sector, the screenshot slots and the references was written, stock's
// volume included
static inline bool fd_clean_gw(void) { return fd.violations == 0 && fd.stray == 0 && fd.low_touched == 0 && fd_only_known_commands(); }  // the FPGA image's own test
static inline bool fd_clean_any(void) { return fd.gw_touched == 0 && fd.violations == 0 && fd.stray == 0 && fd.low_touched == 0 && fd_only_known_commands(); }
static inline bool fd_clean_shots(void) { return fd_clean_any() && fd.dlog_touched == 0 && fd.ref_touched == 0 && fd.mlog_touched == 0 && fd.wave_touched == 0; }  // the screenshots' own test
static inline bool fd_clean_refs(void) { return fd_clean_any() && fd.dlog_touched == 0 && fd.shot_touched == 0 && fd.mlog_touched == 0 && fd.wave_touched == 0; }  // the references' own test
static inline bool fd_clean_mlog(void) { return fd_clean_any() && fd.dlog_touched == 0 && fd.shot_touched == 0 && fd.ref_touched == 0 && fd.wave_touched == 0; }  // the meter log's own test
static inline bool fd_clean_waves(void) { return fd_clean_any() && fd.dlog_touched == 0 && fd.shot_touched == 0 && fd.ref_touched == 0 && fd.mlog_touched == 0; }  // the waveform records' own test
static inline bool fd_clean(void) { return fd_clean_any() && fd.dlog_touched == 0 && fd.shot_touched == 0 && fd.ref_touched == 0 && fd.mlog_touched == 0 && fd.wave_touched == 0; }  // every other test

#endif
