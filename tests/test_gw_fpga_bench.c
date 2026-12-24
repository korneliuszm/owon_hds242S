// fpga_bench.c and its commands (fpga_bench_scpi.c) on our gateware's Verilated core (gw_model.h), under scope.c and
// scope_hw_fh.c: the bus test with a fault put in, the ADC phase, edges and positions held and given back at the end,
// when the scope writes them, after the idle time; refusals under stock's backend and for values out of range.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fpga_bench.h"
#include "fpga_bench_scpi.h"
#include "gw_model.h"
#include "scope.h"
#include "scope_hw.h"
#include "scope_priv.h"
#include "trigout.h"

uint8_t rec_image[0x674];  // zeroed: scope.c's fallbacks
static unsigned relocked;
void trigout_relocked(void) { relocked++; }
static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static uint32_t accesses, fault_at, ms_ahead, writes_53, keys_put;
static unsigned given_back;

uint16_t fpga_read(uint8_t index) {
    uint16_t v = gw_read(index);
    return ++accesses == fault_at ? v ^ 0x0020U : v;  // a bit lost on the way: the bench must see it
}
void fpga_write(uint8_t index, uint16_t value) {
    accesses++;
    writes_53 += index == 0x53;
    keys_put += index == 0x09 && (value == 0xB007 || value == 0xFA17);  // aliased onto 0B or 0E they'd be taken
    gw_write(index, value);
}
uint32_t board_millis(void) { return gw_millis() + ms_ahead; }
void board_watchdog_feed(void) {}
void log_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("  log: ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    given_back += strstr(fmt, "given back") != NULL;
}

static const scpi_cmd_t cmds[] = {FPGA_BENCH_SCPI_CMDS};

// One line through the parser: its reply, or "" for a set command; *err the error it queued (0 none)
static const char *run(const char *line, int *err) {
    static char buf[256], text[128];
    scpi_out_t out = {.buf = buf, .cap = sizeof buf - 1};
    snprintf(text, sizeof text, "%s", line);
    bool replied = scpi_execute(text, strlen(text), &out);
    size_t n = replied ? out.len : 0;
    while (n && buf[n - 1] == '\n') n--;  // scpi_execute ends a reply with one
    buf[n] = '\0';
    int e = scpi_error_pop();
    while (scpi_error_pop()) {
    }
    if (err) *err = e;
    return buf;
}

static int set(const char *line) {
    int e;
    run(line, &e);
    return e;
}

static void bus(void) {
    struct fpga_bus_result r;
    uint16_t open0 = fpga_read(0x0D), clock0 = fpga_read(0x50);
    CHECK((open0 & 0x1E) != 0);
    CHECK(fpga_bench_bus(100, 0, &r) == FB_NOT_OURS);  // refused while a hardware group is open (full image)
    fpga_write(0x0D, open0 & ~0x1EU);
    fpga_write(0x09, 0x1234);
    uint32_t a0 = accesses;
    uint64_t t0 = gw_clocks();
    CHECK(fpga_bench_bus(20000, 0, &r) == FB_OK);
    CHECK(r.accesses == 20000 && r.errors == 0 && r.first == -1);
    CHECK(fpga_read(0x09) == 0x1234);  // SCRATCH as it was
    CHECK(fpga_read(0x0C) == 1 && fpga_read(0x0D) == (open0 & ~0x1EU));  // ran locked, unlocked again as found
    double per = (double)(gw_clocks() - t0) / (double)(accesses - a0);
    printf("bus test: %.1f clocks an access\n", per);
    CHECK(per > 17 && per < 21);  // fpga.c's timing, back to back

    fault_at = accesses + 8 + 4 * 1000 + 4;  // after the checks, the lock and SCRATCH kept: round 1000's SCRATCH read
    CHECK(fpga_bench_bus(8000, 0, &r) == FB_OK);
    CHECK(r.errors == 1 && r.first == 4 * 1000 + 3 && r.reg == 0x09 && (r.want ^ r.got) == 0x0020);
    fault_at = accesses + 8 + 4 + 3;  // round 1's ID1
    CHECK(fpga_bench_bus(10, 0, &r) == FB_OK);
    CHECK(r.accesses == 12 && r.errors == 1 && r.first == 6 && r.reg == 0x04 && r.want == 0x4453 && r.got == 0x4473);
    fault_at = 0;

    // Seeds whose first random pattern would be B007, FA17 or a complement of one: never sent
    static const uint32_t key_next[] = {0x888CC4EF, 0x713EE607, 0x1EF55E6B, 0xE7477C83};
    for (unsigned i = 0; i < 4; i++) CHECK(fpga_bench_bus(33 * 4, key_next[i], &r) == FB_OK && r.errors == 0);
    CHECK(keys_put == 0);

    const char *reply = run(":DEBug:FPGA:BUS? 4000,7", NULL);
    long v[7];
    CHECK(sscanf(reply, "%ld,%ld,%ld,%ld,%ld,%ld,%ld", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]) == 7);
    CHECK(v[0] == 4000 && v[1] == 0 && v[3] == -1);
    CHECK(relocked == 8);  // once a run that went through
    CHECK(strcmp(run(":DEBug:FPGA:BUS? 0", NULL), "error") == 0);
    CHECK(strcmp(run(":DEBug:FPGA:BUS? 2000001", NULL), "error") == 0);
    CHECK(strcmp(run(":DEBug:FPGA:BUS? 100,1,2", NULL), "error") == 0);
    fpga_write(0x0D, open0);  // the groups and the ADC clock (cleared while shut) as the scope had them
    fpga_write(0x50, clock0);
}

static void phase(void) {
    struct gw_pins p;
    CHECK(set(":DEBug:ADC:PHASe 21") == 0);
    CHECK(fpga_bench_held() == FB_HELD_PHASE && scope_fe_bench != NULL);
    gw_run_us(10);
    gw_get_pins(&p);
    CHECK(p.adc_steps == 21);
    CHECK(strcmp(run(":DEBug:ADC:PHAS?", NULL), "21,0,1") == 0);
    CHECK(set(":DEBug:ADC:PHAS 40") == 0);
    gw_run_us(10);
    gw_get_pins(&p);
    CHECK(p.adc_steps == 40);
    CHECK(set(":DEBug:ADC:PHAS 64") == SCPI_ERR_ILLEGAL_VALUE && set(":DEBug:ADC:PHAS -1") == SCPI_ERR_ILLEGAL_VALUE);
    CHECK(set(":DEBug:ADC:PHAS") == SCPI_ERR_MISSING_PARAM);
    scope_priv_setup(3);  // a full setup, as every record lease ends with: the hold stays
    CHECK(fpga_bench_held() == FB_HELD_PHASE);
    CHECK(set(":DEBug:ADC:END") == 0);
    gw_run_us(10);
    gw_get_pins(&p);
    CHECK(p.adc_steps == 3 && fpga_bench_held() == 0 && scope_fe_bench == NULL);
    CHECK(strcmp(run(":DEBug:ADC:PHAS?", NULL), "3,0,0") == 0);
}

static void edges(void) {
    CHECK(fpga_read(0x50) == 0x29);  // as the backend leaves it: CH1 alone, to both halves
    CHECK(set(":DEBug:ADC:EDGE 1,0") == 0);
    CHECK(fpga_read(0x50) == 0x25 && strcmp(run(":DEBug:ADC:EDGE?", NULL), "1,0,1") == 0);
    CHECK(set(":DEBug:ADC:EDGE 0,1") == 0 && fpga_read(0x50) == 0x29);
    CHECK(set(":DEBug:ADC:EDGE 2,0") == SCPI_ERR_ILLEGAL_VALUE && set(":DEBug:ADC:EDGE 1") == SCPI_ERR_MISSING_PARAM);
    scope_priv_setup(3);
    CHECK(fpga_bench_held() == FB_HELD_EDGES && fpga_read(0x50) == 0x29);
    // CH1 alone at 2 us/div interleaves: the backend writes the ADC clock again, and the hold ends
    unsigned before = given_back;
    scope_set_display(2, false);
    scope_set_timebase(8);
    CHECK(fpga_bench_held() == 0 && given_back == before + 1);
    CHECK(fpga_read(0x50) == 0x23);  // on, half B late, CH1 to both halves, rising edges: the scope's own
    CHECK(set(":DEBug:ADC:EDGE 1,1") == 0 && fpga_read(0x50) == 0x2F);
    CHECK(set(":DEBug:ADC:END") == 0 && fpga_read(0x50) == 0x23);
    scope_set_display(2, true);
    scope_set_timebase(9);
    CHECK(fpga_read(0x50) == 9);
}

static void positions(void) {
    uint16_t own1 = fpga_read(0x62), own2 = fpga_read(0x63);
    CHECK(own1 == scope_fe_pos_dac(1) && own2 == scope_fe_pos_dac(2));
    CHECK(set(":DEBug:ADC:POSition 1,12345") == 0 && fpga_read(0x62) == 12345);
    char want[64];
    snprintf(want, sizeof want, "12345,%u,1", own1);
    CHECK(strcmp(run(":DEBug:ADC:POS? 1", NULL), want) == 0);
    CHECK(set(":DEBug:ADC:POS 2,30000") == 0 && fpga_read(0x63) == 30000);
    CHECK(set(":DEBug:ADC:POS 2,30001") == SCPI_ERR_ILLEGAL_VALUE);
    CHECK(set(":DEBug:ADC:POS 3,100") == SCPI_ERR_ILLEGAL_VALUE);
    CHECK(strcmp(run(":DEBug:ADC:POS? 3", NULL), "error") == 0);
    CHECK(fpga_bench_held() == (FB_HELD_POS1 | FB_HELD_POS2));
    // CH1's position moved by the scope: CH1 given back, the scope's value on the line; CH2 still held
    CHECK(scope_set_pos(1, 10));
    CHECK(fpga_bench_held() == FB_HELD_POS2);
    CHECK(fpga_read(0x62) == scope_fe_pos_dac(1));
    CHECK(fpga_read(0x63) == 30000);
    CHECK(scope_set_pos(1, 0) && fpga_read(0x62) == own1);
    // A range change on CH2 gives CH2 back
    CHECK(set(":DEBug:ADC:POS 1,100") == 0);
    CHECK(scope_set_range_ch(2, 5));
    CHECK(fpga_bench_held() == FB_HELD_POS1 && fpga_read(0x63) == scope_fe_pos_dac(2));
    CHECK(set(":DEBug:ADC:END") == 0 && fpga_read(0x62) == own1 && fpga_bench_held() == 0);
    CHECK(scope_set_range_ch(2, 4) && fpga_read(0x63) == own2);
}

static void idle(void) {
    CHECK(set(":DEBug:ADC:PHAS 7") == 0 && set(":DEBug:ADC:POS 2,500") == 0);
    ms_ahead += FPGA_BENCH_IDLE_MS - 1000U;
    scope_poll();
    CHECK(fpga_bench_held() == (FB_HELD_PHASE | FB_HELD_POS2));
    CHECK(strcmp(run(":DEBug:ADC:PHAS?", NULL), "7,0,1") == 0);  // a query counts as a command
    ms_ahead += FPGA_BENCH_IDLE_MS - 1000U;
    scope_poll();
    CHECK(fpga_bench_held() == (FB_HELD_PHASE | FB_HELD_POS2));
    ms_ahead += 2000U;
    scope_poll();
    gw_run_us(10);
    CHECK(fpga_bench_held() == 0 && fpga_read(0x53) == 3 && fpga_read(0x63) == scope_fe_pos_dac(2));
}

static void refused(void) {
    const struct scope_hw *was = scope_hw;
    scope_hw = &scope_hw_stock;  // a unit on stock's gateware: nothing written
    uint32_t w = writes_53;
    CHECK(set(":DEBug:ADC:PHAS 5") == SCPI_ERR_EXEC && set(":DEBug:ADC:EDGE 1,1") == SCPI_ERR_EXEC);
    CHECK(set(":DEBug:ADC:POS 1,5") == SCPI_ERR_EXEC && set(":DEBug:ADC:END") == 0);
    CHECK(strcmp(run(":DEBug:ADC:PHAS?", NULL), "error") == 0);
    CHECK(writes_53 == w && fpga_bench_held() == 0);
    scope_hw = was;
    // A hold, then stock's gateware (a reload): the hold is dropped, nothing written to stock's registers
    CHECK(set(":DEBug:ADC:PHAS 9") == 0);
    scope_hw = &scope_hw_stock;
    w = writes_53;
    CHECK(set(":DEBug:ADC:END") == 0 && writes_53 == w && fpga_bench_held() == 0 && scope_fe_bench == NULL);
    scope_hw = was;
    gw_run_us(10);
    CHECK(set(":DEBug:ADC:END") == 0 && (fpga_read(0x53) & 0x3F) == 9);  // nothing held: nothing written
    fpga_write(0x53, 3);
}

int main(void) {
    CHECK(gw_open(NULL));
    while (fpga_read(0x49) != 1) {
    }
    scpi_register_table(cmds, sizeof cmds / sizeof cmds[0]);
    sc.ch1.range = sc.ch2.range = 4, sc.ch1.uv = sc.ch2.uv = 200000;  // 200 mV/div: no attenuator to move at boot
    struct fpga_bus_result r;
    CHECK(fpga_bench_bus(100, 0, &r) == FB_NOT_OURS);  // stock's backend until scope_init chose ours
    CHECK(strcmp(run(":DEBug:FPGA:BUS? 100", NULL), "error") == 0);
    scope_init();
    CHECK(scope_hw == &scope_hw_fh);
    bus();
    phase();
    edges();
    positions();
    idle();
    refused();
    CHECK(gw_bus_errors() == 0);
    gw_close();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
