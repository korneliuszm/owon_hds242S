// A fake GD25Q16 (2 MB) on the bus of fpgaflash.c: programs clear bits and wrap in their page, erases take a sector, both
// need WREN and keep the chip busy for a while; the power can go in the middle of either.
#ifndef FAKE_FPGAFLASH_H
#define FAKE_FPGAFLASH_H

#include <stdbool.h>
#include <stdint.h>

#include "fpgaflash.h"

static uint8_t mem[FF_SIZE];
static struct {
    uint32_t id, addr, now, busy_until;
    uint8_t cmd, page[FF_PAGE];
    int n, len;
    bool wel, held, selected, dead, protect;
    long budget;                 // operations until the power goes; -1 never
    long corrupt;                // the Nth program leaves a wrong bit; 0 none
    unsigned long ops;
    unsigned wrong, outside;     // a command while busy or without the pins; a write outside the slots
    unsigned golden_writes, primary_writes;
} c;

static unsigned rnd(void) {
    static unsigned s = 1;
    s = s * 1103515245U + 12345U;
    return s >> 16;
}

static void note(uint32_t a) {
    if (a < FF_PRIMARY + FF_SLOT) c.primary_writes++;
    else if (a >= FF_GOLDEN && a < FF_GOLDEN + FF_SLOT) c.golden_writes++;
    else c.outside++;
}

static bool power(void) {  // false: it goes now, in the middle of the operation
    c.ops++;
    if (c.budget < 0) return true;
    if (c.budget-- > 0) return true;
    c.dead = true;
    return false;
}

static void chip_select(bool on) {
    if (!c.held) c.wrong++;
    if (on == c.selected) c.wrong++;
    c.selected = on;
    if (on) {
        c.n = c.len = 0;
        c.addr = 0;
        return;
    }
    if (c.dead) return;
    if (c.cmd == 0x06 && c.n == 1) c.wel = true;
    if (c.cmd == 0x20 && c.n == 4 && c.wel) {
        c.wel = false;
        uint32_t s = c.addr & ~(FF_SECTOR - 1U);
        note(s);
        bool whole = power();
        for (uint32_t i = 0; i < FF_SECTOR && !c.protect; i++) {
            if (whole || rnd() % 2U) mem[s + i] = 0xFF;
        }
        c.busy_until = c.now + 45000U;
    }
    if (c.cmd == 0x02 && c.n > 4 && c.wel) {
        c.wel = false;
        note(c.addr);
        bool whole = power();
        int part = whole ? c.len : (int)(rnd() % (unsigned)c.len);
        for (int i = 0; i < part && !c.protect; i++) {
            uint32_t a = (c.addr & ~(FF_PAGE - 1U)) | ((c.addr + (uint32_t)i) % FF_PAGE);
            mem[a] &= c.page[i];
        }
        if (c.corrupt && --c.corrupt == 0) mem[c.addr] ^= 1U;
        c.busy_until = c.now + 700U;
    }
}

static uint8_t chip_xfer(uint8_t out) {
    c.now += 1;
    if (!c.held || !c.selected) c.wrong++;
    if (c.dead) return 0;
    int n = c.n++;
    bool busy = (int32_t)(c.busy_until - c.now) > 0;
    if (n == 0) {
        c.cmd = out;
        if (busy && out != 0x05) c.wrong++;
        return 0;
    }
    if (c.cmd == 0x05) return (uint8_t)(busy | c.wel << 1);
    if (c.cmd == 0x9F) return (uint8_t)(c.id >> (8 * (3 - n)));
    if (n <= 3) {
        c.addr = c.addr << 8 | out;
        return 0;
    }
    if (c.cmd == 0x03) return mem[c.addr++ % FF_SIZE];
    if (c.cmd == 0x02 && c.len < (int)FF_PAGE) c.page[c.len++] = out;
    return 0;
}

static void chip_feed(void) {}
static uint32_t chip_us(void) { return c.now += 1; }
static const struct df_bus bus = {chip_select, chip_xfer, chip_feed, chip_us};
static void hold(bool on) { c.held = on; }

#endif
