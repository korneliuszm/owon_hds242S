#include "loader_mgr.h"

#include "beep.h"
#include "board.h"
#include "boardmap.h"
#include "flash.h"
#include "loader_blobs.h"
#include "loader_update.h"
#include "log.h"
#include "modes.h"
#include "scpi.h"

const uint8_t *loader_mgr_mem = SLOTS_MEM;  // the flash; a host test points it at a fake

#define AUTO_AFTER_MS 5000U   // after boot: screens and settings are up
#define TOAST_LEAD_MS 300U    // the toast gets a frame before the CPU stalls

enum { IDLE, REQUESTED, SCHEDULED };
enum last { L_NONE, L_DONE, L_FAILED, L_CUT, L_BATTERY };
static int phase = IDLE;
static bool auto_done;
static enum last last_result;
static uint32_t write_at;
static long cut_budget, cut_left;  // :DEBug:LOADer:CUT: flash operations allowed before a simulated power cut
static bool cut_hit;
static int booted = LU_BOOTED_UNKNOWN;  // whose loader started this boot, from the mailbox (C9)

static struct lu_blob blob_now(void) {
    return (struct lu_blob){{loader_blob_a, NULL}, {loader_blob_a_len, loader_blob_a_len}, loader_blob_b_patch,
                            loader_blob_b_patch_len};
}

// The test hook: counts erases and programs of a slot write, then fails every one (the header is never written)
static bool cut(void) {
    if (cut_budget > 0 && cut_left-- <= 0) cut_hit = true;
    return cut_hit;
}
static bool op_erase(uint32_t addr) { return !cut() && flash_erase_page(addr); }
static bool op_program(uint32_t addr, const void *d, size_t n) { return !cut() && flash_program(addr, d, n); }

static struct lu_flash flash_ops(void) {
    return (struct lu_flash){loader_mgr_mem, op_erase, op_program, flash_arm_slot, board_watchdog_feed, booted};
}

void loader_mgr_mailbox(uint32_t word, uint32_t check) {
    booted = LU_BOOTED_UNKNOWN;
    if (check != ~word) return;
    if (word == MAILBOX_FROM_A) booted = LU_BOOTED_A;
    else if (word == MAILBOX_FROM_B) booted = LU_BOOTED_B;
}

void loader_mgr_reset(void) {
    booted = LU_BOOTED_UNKNOWN;
    phase = IDLE;
    auto_done = cut_hit = false;
    last_result = L_NONE;
    cut_budget = 0;
}

// Slots are written only under a stage 0 that looks for them here: under an older one (V2; 1 MB: V3) ours would
// overwrite the loaders it starts, and it could start none of ours
static uint32_t stage0_version(void) { return boardmap_stage0_version(loader_mgr_mem, boardmap()); }
bool loader_mgr_stage0_ok(void) {
#ifdef BOARD_HDS242S_V12
    if (!boardmap()->is_1m) return false;  // this build's slot B reaches into a 512 KB board's per-unit pages
#endif
    return stage0_version() >= boardmap()->stage0_version;
}

bool loader_mgr_ready(void) {
    if (!loader_mgr_stage0_ok()) return true;  // an older stage 0 judges its own slots, else starts this image again
    struct slots s;
    slots_scan(loader_mgr_mem, &s);
    return s.active >= 0;
}

void loader_mgr_about(char *out, unsigned size) {
    struct slots s;
    slots_scan(loader_mgr_mem, &s);
    char t[40] = "Loader ";
    unsigned n = 7;
    for (int i = 0; i < 2; i++) {
        char v[12];
        unsigned k = 0;
        if (s.slot[i].valid) {
            for (uint32_t x = s.slot[i].version; x || !k; x /= 10U) v[k++] = (char)('0' + x % 10U);
            t[n++] = 'V';
            while (k) t[n++] = v[--k];
        } else {
            t[n++] = '-';
        }
        t[n++] = ' ';
        t[n++] = i ? 'B' : 'A';
        if (!i) t[n++] = ',', t[n++] = ' ';
    }
    t[n] = 0;
    for (n = 0; t[n] && n + 1 < size; n++) out[n] = t[n];
    if (size) out[n] = 0;
}

static void run_write(uint32_t now) {
    if (!loader_mgr_stage0_ok()) return;
    struct lu_flash f = flash_ops();
    struct lu_blob b = blob_now();
    last_result = L_NONE;
    for (int pass = 0; pass < 2; pass++) {  // a second pass restores the spare slot when neither one booted
        struct lu_plan p;
        lu_plan(&f, &b, &p);
        if (p.status != LU_NEEDED) break;
        beep_stop();  // the write holds the main loop, where beep_poll ends a sound
        log_printf("loader: writing slot %c, version %lu", SLOT_NAME(p.target), (unsigned long)p.blob_version);
        cut_hit = false;
        cut_left = cut_budget;
        bool ok = lu_write(&f, &b, &p);
        last_result = ok ? L_DONE : cut_hit ? L_CUT : L_FAILED;
        cut_budget = 0;  // one cut per request
        log_printf("loader: slot %c %s", SLOT_NAME(p.target), ok ? "written" : cut_hit ? "write cut (test)" : "write FAILED");
        if (!ok) break;
    }
    if (last_result != L_NONE) modes_toast(last_result == L_DONE ? "Loader updated" : "Loader update failed", now);
}

void loader_mgr_poll(uint32_t now, bool quiet, int battery_mv, bool usb_power) {
    if (!quiet) return;
    if (phase == IDLE && !auto_done && now >= AUTO_AFTER_MS) {
        if (!loader_mgr_stage0_ok()) {
            log_printf("loader: stage 0 V%lu is older than this layout: no slot writes",
                       (unsigned long)stage0_version());
            auto_done = true;
            return;
        }
        struct lu_flash f = flash_ops();
        struct lu_blob b = blob_now();
        struct lu_plan p;
        lu_plan(&f, &b, &p);
        if (p.status == LU_NEEDED) phase = REQUESTED;
        else auto_done = true;  // up to date, or nothing sane to write
    }
    if (phase == REQUESTED) {
        if (battery_mv < 0 && !usb_power) return;  // no reading yet
        if (!usb_power && battery_mv < LOADER_MIN_MV) {
            if (!auto_done) log_printf("loader: update waits, cell %d mV", battery_mv);
            last_result = L_BATTERY;
            auto_done = true;  // asked again by :SYSTem:LOADer:UPDate, or next boot
            phase = IDLE;
            return;
        }
        modes_toast("Updating loader", now);
        write_at = now + TOAST_LEAD_MS;
        phase = SCHEDULED;
    } else if (phase == SCHEDULED && (int32_t)(now - write_at) >= 0) {
        run_write(now);
        auto_done = true;
        phase = IDLE;
    }
}

// --- SCPI -----------------------------------------------------------------------------------------------

static int s_update(const scpi_req_t *req) {
    (void)req;
    if (!loader_mgr_stage0_ok()) return SCPI_ERR_EXEC;  // the slots stay as the older stage 0 needs them
    if (phase == IDLE) phase = REQUESTED;  // at the next quiet moment, even without the boot delay
    return SCPI_OK;
}

// :SYSTem:LOADer:SLOTs? -> <active A|B|NONE>,<version A>,<version B> (0: not valid),<this image's loader>,
// <CURRENT|NEEDED|BADBLOB|STAGE0 (stage 0 older than the layout: no writes)>,<last write NONE|DONE|FAILED|CUT|BATTERY>,
// <A|B|? whose loader started this boot>
static int q_slots(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    struct lu_flash f = flash_ops();
    struct lu_blob b = blob_now();
    struct lu_plan p;
    lu_plan(&f, &b, &p);
    static const char *const status[] = {"CURRENT", "NEEDED", "BADBLOB"};
    static const char *const lastname[] = {"NONE", "DONE", "FAILED", "CUT", "BATTERY"};
    bool s0 = loader_mgr_stage0_ok();
    scpi_out_str(out, p.slots.active < 0 ? "NONE" : p.slots.active ? "B" : "A");
    for (int i = 0; i < 2; i++) {
        scpi_out_str(out, ",");
        scpi_out_int(out, p.slots.slot[i].valid ? (long)p.slots.slot[i].version : 0);
    }
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)p.blob_version);
    scpi_out_str(out, ",");
    scpi_out_str(out, s0 ? status[p.status] : "STAGE0");
    scpi_out_str(out, ",");
    scpi_out_str(out, lastname[last_result]);
    scpi_out_str(out, booted == LU_BOOTED_A ? ",A" : booted == LU_BOOTED_B ? ",B" : ",?");
    return SCPI_OK;
}

// :DEBug:LOADer:CUT <n>: the next slot write stops after n flash operations (0 clears it), as a power cut would
static int s_cut(const scpi_req_t *req) {
    long n;
    if (!scpi_param_long(req->params, &n)) return SCPI_ERR_MISSING_PARAM;
    if (n < 0 || n > 100) return SCPI_ERR_ILLEGAL_VALUE;
    cut_budget = n;
    return SCPI_OK;
}

static const scpi_cmd_t cmds[] = {
    {":SYSTem:LOADer:UPDate", s_update, NULL, NULL},
    {":SYSTem:LOADer:SLOTs", NULL, q_slots, NULL},
    {":DEBug:LOADer:CUT", s_cut, NULL, NULL},
};

void loader_mgr_register(void) { SCPI_REGISTER(cmds); }
