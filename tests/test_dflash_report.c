// dflash_report.c (:DEBug:DFLASH?) on the fake chip: identity, state, the store text, the clock, and the newest ring
// record as v<version>:<length>:<CRC-32>, or "none" for an empty ring.
#include <stdio.h>
#include <string.h>

#include "crc32.h"
#include "dataflash.h"
#include "dflash_report.h"
#include "fake_dataflash.h"
#include "settings_log.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static char buf[REPORT_MIN];

int main(void) {
    fd_reset();
    df_init(&fd_bus);
    CHECK(df_open() == DF_READY);
    CHECK(dflash_report(buf, sizeof buf - 1, "x", 1) == 0);  // too small a buffer: nothing
    size_t n = dflash_report(buf, sizeof buf, "data flash ring (empty)", 30000000U);
    CHECK(n == strlen(buf) && n > 0);
    CHECK(strstr(buf, "jedec=C84017,state=ready,") == buf);
    CHECK(strstr(buf, ",store=data flash ring (empty),sck=30000000,") != NULL);
    CHECK(strstr(buf, ",ring=none") != NULL && strstr(buf, "internal") == NULL);
    uint8_t rec[40];
    for (unsigned i = 0; i < sizeof rec; i++) rec[i] = (uint8_t)(i * 7U + 1U);
    CHECK(slog_write(df_ring(), 3, rec, sizeof rec));
    dflash_report(buf, sizeof buf, "data flash ring", 15000000U);
    char want[40];
    snprintf(want, sizeof want, ",ring=v3:40:%08X", (unsigned)crc32(0, rec, sizeof rec));
    CHECK(strstr(buf, want) != NULL && strstr(buf, ",sck=15000000,") != NULL);
    printf("%s\n", fails ? "dflash_report: FAILED" : "dflash_report: OK");
    return fails != 0;
}
