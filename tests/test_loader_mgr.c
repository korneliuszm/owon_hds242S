// loader_mgr.c on a fake flash, fake board and a fake blob: when a slot write starts (boot delay, quiet moment,
// cell or USB power), what the SCPI commands say, the :DEBug:LOADer:CUT hook, and the guard armed around a write.
#include <stdlib.h>

#include "flash_policy.h"
#include "loader_blobs.h"
#include "loader_mgr.h"
#include "scpi.h"
#include "slot_fixtures.h"

static uint8_t mem[FLASH_BYTES];
static uint32_t on, need;  // the board under test: its stage 0 and the version slots need
#define BLOB_VERSION 5U  // make_fake_blobs.py: 3000 bytes, two pages

// ---- fakes of what loader_mgr.c calls ----
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) { (void)fmt; }
static char toast_text[40];
static int toasts;
void modes_toast(const char *text, uint32_t now) {
    (void)now;
    strncpy(toast_text, text, sizeof toast_text - 1);
    toasts++;
}
static int armed = -1, violations, writes, beep_stops, writes_at_stop = -1;
void beep_stop(void) {  // the write holds the main loop: the buzzer must be off before it starts
    beep_stops++;
    if (writes_at_stop < 0) writes_at_stop = writes;
}
void flash_arm_slot(int slot) { armed = slot; }
bool flash_erase_page(uint32_t addr) {
    if (!flash_policy_app(addr, FLASH_PAGE, armed)) return violations++, false;
    memset(mem + (addr - OURS_BASE), 0xFF, FLASH_PAGE);
    writes++;
    return true;
}
bool flash_program(uint32_t addr, const void *data, size_t n) {
    if (!flash_policy_app(addr, n, armed)) return violations++, false;
    uint8_t *p = mem + (addr - OURS_BASE);
    for (size_t i = 0; i < n; i++) p[i] &= ((const uint8_t *)data)[i];
    writes++;
    return memcmp(p, data, n) == 0;
}

static char reply[256];
static void run(const char *line) {
    char buf[128];
    strcpy(buf, line);
    scpi_out_t out = {.buf = reply, .cap = sizeof reply};
    reply[0] = 0;
    if (scpi_execute(buf, strlen(buf), &out)) {
        reply[out.len] = 0;
        if (out.len && reply[out.len - 1] == '\n') reply[out.len - 1] = 0;
    }
}

// Slots at versions VA and VB (0: erased), no main image, a stage 0 of this layout
static void state(uint32_t va, uint32_t vb) {
    memset(mem, 0xFF, sizeof mem);
    put_stage0_tag(mem, on, need);
    uint8_t img[3000];
    if (va) make_loader(img, 3000, 0, va), put_slot(mem, 0, img, 3000, va);
    if (vb) make_loader(img, 3000, 1, vb), put_slot(mem, 1, img, 3000, vb);
    writes = toasts = violations = beep_stops = 0;
    armed = writes_at_stop = -1;
    toast_text[0] = 0;
    loader_mgr_reset();
}

static bool is(const char *want) { return strcmp(reply, want) == 0; }

static void slots_query(const char *want) {
    run(":SYSTem:LOADer:SLOTs?");
    if (!is(want)) printf("  SLOTs? gave \"%s\", wanted \"%s\"\n", reply, want), fails++;
}

// Polls until the write is over: the boot delay, then the toast, then the write 300 ms later
static void settle(uint32_t from, int mv, bool usb) {
    for (uint32_t t = from; t < from + 20000; t += 100) loader_mgr_poll(t, true, mv, usb);
}

static void all(bool is_1m) {
    memset(mem, 0xFF, sizeof mem);
    if (is_1m) put_stage0_tag(mem, STAGE0_BASE_1M, STAGE0_VERSION_1M);
    boardmap_init(mem);  // once, as at a start: the older stage 0 further down stays on this board
    CHECK(boardmap()->is_1m == is_1m);
    on = boardmap()->stage0_base, need = boardmap()->stage0_version;
    scpi_init("SER", "0.1");
    loader_mgr_register();

    // Boot at version 4 with a version 5 loader in the image: the write waits for the boot delay and the quiet moment
    state(4, 0);
    CHECK(loader_mgr_ready());
    slots_query("A,4,0,5,NEEDED,NONE,?");
    char about[40];
    loader_mgr_about(about, sizeof about);  // About's line: an empty slot is a dash
    CHECK(strcmp(about, "Loader V4 A, - B") == 0);
    loader_mgr_about(about, 9);
    CHECK(strcmp(about, "Loader V") == 0);
    loader_mgr_poll(1000, true, 4000, false);
    loader_mgr_poll(6000, false, 4000, false);  // not quiet: a key is down
    CHECK(writes == 0 && toasts == 0);
    loader_mgr_poll(6000, true, 4000, false);
    CHECK(writes == 0 && strcmp(toast_text, "Updating loader") == 0);  // the toast first, a frame before the stall
    loader_mgr_poll(6100, true, 4000, false);
    CHECK(writes == 0 && beep_stops == 0);
    loader_mgr_poll(6300, true, 4000, false);
    CHECK(writes > 0 && violations == 0 && armed == -1);
    CHECK(beep_stops == 1 && writes_at_stop == 0);  // silenced before the first erase
    CHECK(strcmp(toast_text, "Loader updated") == 0);
    slots_query("B,4,5,5,CURRENT,DONE,?");
    loader_mgr_about(about, sizeof about);
    CHECK(strcmp(about, "Loader V4 A, V5 B") == 0);
    uint8_t want_b[3000];  // slot B was rebuilt from A's image and the patch: it must be B's link exactly
    FILE *fb = fopen(FAKE_B_BIN, "rb");
    CHECK(fb && fread(want_b, 1, sizeof want_b, fb) == sizeof want_b);
    if (fb) fclose(fb);
    CHECK(memcmp(mem + (SLOT_B_BASE - OURS_BASE), want_b, sizeof want_b) == 0);
    int w = writes;
    settle(7000, 4000, false);
    CHECK(writes == w);  // once only

    // Cell too low and no USB: nothing is written, and it says why; USB power, or a better cell, lets it go
    state(4, 0);
    settle(6000, 3600, false);
    CHECK(writes == 0);
    slots_query("A,4,0,5,NEEDED,BATTERY,?");
    run(":SYSTem:LOADer:UPDate");
    settle(30000, 3600, false);
    CHECK(writes == 0);
    run(":SYSTem:LOADer:UPDate");
    settle(40000, 3600, true);  // USB configured
    CHECK(writes > 0);
    slots_query("B,4,5,5,CURRENT,DONE,?");
    state(4, 0);
    run(":SYSTem:LOADer:UPDate");
    settle(2000, -1, false);  // no cell reading yet, no USB: waits
    CHECK(writes == 0);
    settle(9000, 3751, false);
    CHECK(writes > 0);

    // Up to date, newer, or the same with the other slot there: no write at all
    uint32_t pairs[][2] = {{5, 5}, {6, 0}, {7, 6}};
    for (unsigned i = 0; i < sizeof pairs / sizeof pairs[0]; i++) {
        state(pairs[i][0], pairs[i][1]);
        run(":SYSTem:LOADer:UPDate");
        settle(6000, 4000, true);
        if (writes) printf("  wrote for %u,%u\n", pairs[i][0], pairs[i][1]), fails++;
    }
    state(5, 0);  // same version, spare missing: restored
    CHECK(loader_mgr_ready());
    settle(6000, 4000, true);
    CHECK(writes > 0);
    slots_query("A,5,5,5,CURRENT,DONE,?");

    // Neither slot boots: A, then the spare B, in one go
    state(0, 0);
    CHECK(!loader_mgr_ready());
    settle(6000, 4000, true);
    slots_query("A,5,5,5,CURRENT,DONE,?");

    // :DEBug:LOADer:CUT n: the write stops after n flash operations; the old loader still boots; the next run completes
    for (int n = 1; n <= 5; n++) {  // six operations: header erase, two pages (erase, program each), header
        state(4, 0);
        char cmd[40];
        snprintf(cmd, sizeof cmd, ":DEBug:LOADer:CUT %d", n);
        run(cmd);
        settle(6000, 4000, true);
        CHECK(armed == -1 && violations == 0);
        slots_query("A,4,0,5,NEEDED,CUT,?");
        CHECK(strcmp(toast_text, "Loader update failed") == 0);
        struct slots s;
        slots_scan(mem, &s);
        CHECK(s.active == 0 && !s.slot[1].valid);
        run(":SYSTem:LOADer:UPDate");  // the cut was for one write only
        settle(40000, 4000, true);
        slots_query("B,4,5,5,CURRENT,DONE,?");
    }
    run(":DEBug:LOADer:CUT 101");
    run(":SYST:ERR?");
    CHECK(strncmp(reply, "-224", 4) == 0 || strncmp(reply, "-2", 2) == 0);
    run(":DEBug:LOADer:CUT");
    run(":SYST:ERR?");
    CHECK(reply[0] == '-');

    // Review C9 through the mailbox: A 4 good, B 5 bad, the scope started through A (F2): loader 5 is current, the
    // carried loader goes nowhere, and the bad B is never taken for the spare to keep
    state(4, 5);
    loader_mgr_mailbox(MAILBOX_FROM_A, ~MAILBOX_FROM_A);
    slots_query("B,4,5,5,CURRENT,NONE,A");
    settle(6000, 4000, true);
    CHECK(writes == 0);
    state(4, 5);
    loader_mgr_mailbox(MAILBOX_FROM_B, ~MAILBOX_FROM_B);
    slots_query("B,4,5,5,CURRENT,NONE,B");
    state(4, 5);
    loader_mgr_mailbox(MAILBOX_FROM_A, MAILBOX_FROM_A);  // no complement: not a word from the loader
    slots_query("B,4,5,5,CURRENT,NONE,?");
    state(4, 5);
    loader_mgr_mailbox(MAILBOX_LOADER, ~MAILBOX_LOADER);  // another word
    slots_query("B,4,5,5,CURRENT,NONE,?");
    // A empty, B 4, started through B: loader 5 goes to A as before
    state(0, 4);
    loader_mgr_mailbox(MAILBOX_FROM_B, ~MAILBOX_FROM_B);
    slots_query("B,0,4,5,NEEDED,NONE,B");
    settle(6000, 4000, true);
    slots_query("A,5,4,5,CURRENT,DONE,B");

    // Under an older stage 0 (V2's tag, or none; on 1 MB PR #11's 3) no slot is ever written: it would overwrite the loaders that stage 0
    // starts. SLOTs? says STAGE0, UPDate is refused, and :SYSTem:LOADer may still go to stage 0 (its own judgement)
    for (uint32_t tag = 0; tag < need; tag++) {
        state(0, 0);
        if (tag) put_stage0_tag(mem, on, tag);
        else memset(mem + (on - OURS_BASE) + STAGE0_TAG_OFF, 0xFF, 8);  // untagged: version 1
        CHECK(!loader_mgr_stage0_ok() && loader_mgr_ready());
        slots_query("NONE,0,0,5,STAGE0,NONE,?");
        while (scpi_error_pop()) {
        }
        run(":SYSTem:LOADer:UPDate");
        CHECK(scpi_error_pop() == SCPI_ERR_EXEC);
        settle(0, 4000, true);
        CHECK(writes == 0 && toasts == 0 && violations == 0);
        state(4, 0);
        put_stage0_tag(mem, on, tag ? tag : 1);
        slots_query("A,4,0,5,STAGE0,NONE,?");
        settle(0, 4000, true);
        CHECK(writes == 0 && toasts == 0);
    }
    state(0, 0);
    put_stage0_tag(mem, on, need + 1);  // a newer stage 0 keeps this layout's slots
    CHECK(loader_mgr_stage0_ok());
    settle(0, 4000, true);
    slots_query("A,5,5,5,CURRENT,DONE,?");

}

int main(void) {
    loader_mgr_mem = mem;
#ifdef BOARD_HDS242S_V12  // that build writes no slot on a 512 KB board: slot B would reach its per-unit pages
    boardmap_init(mem);
    on = boardmap()->stage0_base, need = boardmap()->stage0_version;
    scpi_init("SER", "0.1");
    loader_mgr_register();
    state(4, 0);
    run(":SYSTem:LOADer:UPDate");
    settle(6000, 4000, true);
    CHECK(!boardmap()->is_1m && !loader_mgr_stage0_ok() && writes == 0);
#else
    all(false);
#endif
    all(true);
    printf("%s\n", fails ? "loader_mgr: FAILED" : "loader_mgr: OK");
    return fails != 0;
}
