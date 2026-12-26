#include "usb_info.h"

#include "board.h"
#include "boardmap.h"
#include "clock.h"
#include "dataflash.h"
#include "layout.h"
#include "shots.h"
#include "slots.h"
#include "usb.h"

static const char *fw_model = "", *fw_version = "";
static struct slots slots;

void usb_info_init(const char *model, const char *version) {
    fw_model = model;
    fw_version = version;
}

void usb_info_refresh(void) { slots_scan(SLOTS_MEM, &slots); }

static void slot_line(struct tw *w, const char *key, const struct slot_info *s) {
    tw_str(w, key);
    if (!s->valid) {
        tw_str(w, "=none\n");
        return;
    }
    tw_str(w, "=version ");
    tw_u(w, s->version);
    tw_str(w, " crc32 ");
    tw_hex(w, s->crc, 8);
    tw_chr(w, '\n');
}

void usb_info_text(struct tw *w) {
    const struct df_info *di = df_info();
    tw_str(w, "device=FreeHDS ");
    tw_str(w, fw_model);
    tw_chr(w, '\n');
    tw_kv(w, "firmware", fw_version);
    tw_kv(w, "serial", usb_serial());
    tw_kvu(w, "layout", LAYOUT_NUMBER);
    slot_line(w, "loader_a", &slots.slot[0]);
    slot_line(w, "loader_b", &slots.slot[1]);
    tw_kv(w, "loader_boot", slots.active < 0 ? "none" : slots.active ? "B" : "A");
    tw_str(w, "data_flash_jedec=");
    for (unsigned i = 0; i < 3; i++) tw_hex(w, di->jedec[i], 2);
    tw_chr(w, '\n');
    tw_kv(w, "data_flash_state", df_state_name(di->state));
    tw_kvu(w, "shots", shots_count());
    tw_str(w, "cal_bin=per-unit pages 0x");
    tw_hex(w, boardmap()->calbin, 8);
    tw_str(w, "-0x");
    tw_hex(w, boardmap()->calbin + CALBIN_SIZE - 1U, 8);
    tw_str(w, ", read only\n");
    char when[CLOCK_NOW_TEXT];
    tw_kv(w, "time", clock_now_text(when, board_millis()) ? when : "not set");
}
