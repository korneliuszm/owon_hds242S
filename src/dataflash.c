#include "dataflash.h"

#include <string.h>

#include "crc32.h"
#include "dataflash_policy.h"
#include "hot.h"

#define CMD_RDSR1 0x05U
#define CMD_RDSR2 0x35U
#define CMD_WREN 0x06U
#define CMD_READ 0x03U
#define CMD_PP 0x02U
#define CMD_SE 0x20U
#define CMD_JEDEC 0x9FU
#define SR1_WIP 0x01U
#define SR1_WEL 0x02U

// Limits are the datasheet's worst cases (GD25Q64E AC characteristics: page program 4 ms, sector erase 800 ms) with
// room (the Macronix part's are to be checked); a wait that reaches them is a fault, not a delay to wait out.
#define PROG_MAX_US 20000U
#define ERASE_MAX_US 2000000U
#define OPEN_BUSY_MAX_US 1500000U  // an erase the last boot started may still run

#define SUPER_LEN 64U

static struct {
    const struct df_bus *bus;
    struct df_info info;
    bool can_write;  // the JEDEC gate passed
    bool op_active;  // an erase from df_erase_start is running
    uint32_t op_t0;
} D;

static void sel(bool on) { D.bus->select(on); }
static uint8_t xf(uint8_t b) { return D.bus->xfer(b); }

static uint8_t read_sr(uint8_t cmd) {
    sel(true);
    xf(cmd);
    uint8_t v = xf(0);
    sel(false);
    return v;
}

// A command with a 24-bit address: CS stays low for the caller to send or receive data
static void begin_addr(uint8_t cmd, uint32_t addr) {
    sel(true);
    xf(cmd);
    xf((uint8_t)(addr >> 16));
    xf((uint8_t)(addr >> 8));
    xf((uint8_t)addr);
}

static bool write_enable(void) {
    sel(true);
    xf(CMD_WREN);
    sel(false);
    return (read_sr(CMD_RDSR1) & SR1_WEL) != 0;  // a refused WREN would make the program or erase a silent no-op
}

// Polls WIP until it clears: false after MAX_US
static bool wait_idle(uint32_t max_us, uint32_t *took) {
    uint32_t t0 = D.bus->us();
    for (;;) {
        D.bus->feed();
        bool wip = (read_sr(CMD_RDSR1) & SR1_WIP) != 0;
        uint32_t el = D.bus->us() - t0;
        if (!wip || el > max_us) {
            *took = el;
            return !wip;
        }
    }
}

static void note(uint32_t *last, uint32_t *max, uint32_t us) {
    *last = us;
    if (us > *max) *max = us;
}

uint32_t df_now_us(void) { return D.bus->us(); }

bool df_busy(void) {
    if (!D.op_active) return false;
    D.bus->feed();
    uint32_t el = D.bus->us() - D.op_t0;
    if (!(read_sr(CMD_RDSR1) & SR1_WIP)) {
        note(&D.info.last_erase_us, &D.info.max_erase_us, el);
        D.op_active = false;
        return false;
    }
    if (el > ERASE_MAX_US) {  // never finished: the next command's checks will fail
        D.info.errors++;
        D.op_active = false;
        return false;
    }
    return true;
}

static void settle(void) {
    while (df_busy()) {
    }
}

void df_read(uint32_t addr, void *buf, size_t n) {
    uint8_t *p = buf;
    settle();
    begin_addr(CMD_READ, addr);
    for (size_t i = 0; i < n; i++) {
        p[i] = xf(0);
        if ((i & 0xFFU) == 0xFFU) D.bus->feed();
    }
    sel(false);
}

static bool is_erased(uint32_t addr, uint32_t n) {
    uint8_t b[64];
    while (n) {
        uint32_t k = n < sizeof b ? n : (uint32_t)sizeof b;
        df_read(addr, b, k);
        for (uint32_t i = 0; i < k; i++) {
            if (b[i] != 0xFFU) return false;
        }
        addr += k;
        n -= k;
    }
    return true;
}

static bool matches(uint32_t addr, const uint8_t *p, size_t n) {
    uint8_t b[64];
    while (n) {
        size_t k = n < sizeof b ? n : sizeof b;
        df_read(addr, b, k);
        if (memcmp(b, p, k) != 0) return false;
        addr += k;
        p += k;
        n -= k;
    }
    return true;
}

bool df_program(uint32_t addr, const void *data, size_t n) {
    if (!D.can_write || !dataflash_policy_write(addr, n)) {
        D.info.refused++;
        return false;
    }
    const uint8_t *p = data;
    settle();
    for (size_t done = 0; done < n;) {
        uint32_t at = addr + (uint32_t)done;
        size_t room = DF_PAGE - at % DF_PAGE, k = n - done < room ? n - done : room;
        if (!write_enable()) {
            D.info.errors++;
            return false;
        }
        begin_addr(CMD_PP, at);
        for (size_t i = 0; i < k; i++) xf(p[done + i]);
        sel(false);
        uint32_t took;
        bool ok = wait_idle(PROG_MAX_US, &took);
        note(&D.info.last_prog_us, &D.info.max_prog_us, took);
        if (!ok) {
            D.info.errors++;
            return false;
        }
        done += k;
    }
    D.info.progs++;
    if (!matches(addr, p, n)) {
        D.info.errors++;
        return false;
    }
    return true;
}

bool df_erase_start(uint32_t addr) {
    if (!D.can_write || !dataflash_policy_erase(addr)) {
        D.info.refused++;
        return false;
    }
    settle();
    if (!write_enable()) {
        D.info.errors++;
        return false;
    }
    begin_addr(CMD_SE, addr);
    sel(false);
    D.op_active = true;
    D.op_t0 = D.bus->us();
    D.info.erases++;
    return true;
}

bool df_erase(uint32_t addr) {
    if (!df_erase_start(addr)) return false;
    settle();
    if (!is_erased(addr, DF_SECTOR)) {
        D.info.errors++;
        return false;
    }
    return true;
}

void df_status(void) {
    D.info.sr1 = read_sr(CMD_RDSR1);
    // 35h is GigaDevice's second status register, but another command on other makers' chips: never sent to those
    D.info.sr2 = D.info.jedec[0] == DF_JEDEC_GD >> 16 ? read_sr(CMD_RDSR2) : 0;
}

const struct df_info *df_info(void) { return &D.info; }

const char *df_state_name(enum df_state s) {
    switch (s) {
    case DF_CLOSED: return "closed";
    case DF_ABSENT: return "absent";
    case DF_WRONG_ID: return "wrong id";
    case DF_NOT_OURS: return "region not ours";
    case DF_READ_ONLY: return "read only";
    case DF_FAULT: return "fault";
    case DF_READY: return "ready";
    }
    return "?";
}

void df_init(const struct df_bus *bus) {
    memset(&D, 0, sizeof D);
    D.bus = bus;
}

// ---- Superblock (docs/internals.md "Settings storage"): magic, version, region table, FAT state, CRC; written once ----

static void wr32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t rd32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void super_image(uint8_t *b) {
    memset(b, 0, SUPER_LEN);
    wr32(b + 0, DF_SUPER_MAGIC);
    wr32(b + 4, DF_SUPER_VERSION);
    wr32(b + 8, DF_RAW_BASE);
    wr32(b + 12, DF_RAW_SIZE);
    wr32(b + 16, DF_RING_BASE);
    wr32(b + 20, DF_RING_UNITS);
    wr32(b + 24, DF_SECTOR);
    wr32(b + 28, DF_FAT_STOCK);
    wr32(b + SUPER_LEN - 4U, crc32(0, b, SUPER_LEN - 4U));
}

// 0 not a superblock of ours (bad magic or CRC), 1 ours and this layout, 2 ours but another layout
static int super_check(const uint8_t *b) {
    if (rd32(b) != DF_SUPER_MAGIC || rd32(b + SUPER_LEN - 4U) != crc32(0, b, SUPER_LEN - 4U)) return 0;
    return rd32(b + 4) >= DF_SUPER_VERSION && rd32(b + 16) == DF_RING_BASE && rd32(b + 20) == DF_RING_UNITS &&
                   rd32(b + 24) == DF_SECTOR
               ? 1
               : 2;
}

static enum df_state open_super(void) {
    uint8_t b[SUPER_LEN];
    df_read(DF_SUPER_BASE, b, sizeof b);
    int ok = super_check(b);
    if (ok == 1) return DF_READY;
    if (ok == 2) return DF_NOT_OURS;
    // Not ours yet. Only a blank region, or a torn superblock of ours (damage confined to its 64 bytes), is claimed.
    bool body_blank = is_erased(DF_SUPER_BASE + SUPER_LEN, DF_SECTOR - SUPER_LEN);
    if (!body_blank || !is_erased(DF_RING_BASE, DF_RING_END - DF_RING_BASE)) return DF_NOT_OURS;
    bool head_blank = true;
    for (unsigned i = 0; i < sizeof b; i++) head_blank = head_blank && b[i] == 0xFFU;
    if (!head_blank && !df_erase(DF_SUPER_BASE)) return DF_READ_ONLY;
    super_image(b);
    return df_program(DF_SUPER_BASE, b, sizeof b) ? DF_READY : DF_READ_ONLY;
}

SLOW enum df_state df_open(void) {
    const struct df_bus *bus = D.bus;
    df_init(bus);
    // An erase of the last boot may still run (the chip answers only status reads meanwhile). 0xFF is an empty bus.
    uint8_t sr = read_sr(CMD_RDSR1);
    uint32_t took;
    if ((sr & SR1_WIP) && sr != 0xFFU && !wait_idle(OPEN_BUSY_MAX_US, &took)) return D.info.state = DF_FAULT;
    sel(true);
    xf(CMD_JEDEC);
    for (int i = 0; i < 3; i++) D.info.jedec[i] = xf(0);
    sel(false);
    uint32_t id = (uint32_t)D.info.jedec[0] << 16 | (uint32_t)D.info.jedec[1] << 8 | D.info.jedec[2];
    if (id == 0 || id == 0xFFFFFFU) return D.info.state = DF_ABSENT;
    if (id != DF_JEDEC_GD && id != DF_JEDEC_MX) return D.info.state = DF_WRONG_ID;
    df_status();
    D.can_write = true;
    D.info.state = open_super();
    if (D.info.state != DF_READY) D.can_write = false;  // nothing is written to a chip we did not take over
    return D.info.state;
}

// ---- The settings ring as a log ----

static const struct slog_flash ring = {.addr = DF_RING_BASE, .page = DF_SECTOR, .erase = df_erase, .program = df_program,
                                       .read = df_read, .units = DF_RING_UNITS, .erase_start = df_erase_start,
                                       .busy = df_busy};

const struct slog_flash *df_ring(void) { return &ring; }
