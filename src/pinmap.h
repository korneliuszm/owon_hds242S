// The MCU's half of the pin mapping (docs/gateware-pinmap.md): hardware-free, run on the scope by gateware.c and against
// the gateware by gateware/pinmap/sim/cosim.cpp. Bus lines: 0-15 D0-D15, 16-23 A16-A23, 24 NE, 25 NOE, 26 NWE.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define PM_LINES 27
#define PM_BALLS 200
#define PM_HZ 120000000U
#define PM_MAGIC 0x31504D46U  // "FMP1"; gateware/pinmap/decode.py reads this structure
#define PM_US(x) ((x) * (PM_HZ / 1000000U))

enum { PM_NO_ANSWER = 2, PM_DONE = 3, PM_OTHER_GATEWARE = 5 };

typedef struct {
    uint32_t cycles, clocks, highs, falls;  // MCU cycles and FPGA clocks of one window
} pm_count_t;

typedef struct {
    uint32_t magic, size, state, rounds;
    uint32_t dead;                  // data bits that don't answer
    uint32_t version, balls, seen, twice;
    uint32_t echo_errors, scratch_errors;
    uint32_t map[PM_LINES];         // ball number in both bytes, FF: not found
    pm_count_t survey[PM_BALLS];
    uint32_t burst_n, burst_read;       // accesses in each burst; what its writes left in the scratch register
    pm_count_t burst[4];            // NE and NOE in reads, NE and NWE in writes
} pm_result_t;

void pm_run(pm_result_t *r, uint32_t hold_us, uint32_t rounds);
// The mapping gateware loads the image at from << 16 of its flash: PM_DONE when the order is given
uint32_t pm_reload(uint32_t from, uint32_t hold_us, uint32_t rounds);

// Supplied by the caller
void hw_data_out(int on);           // D0-D15 driven, or inputs
void hw_put(uint32_t lines);        // levels of all 27 lines
uint16_t hw_get(void);              // D0-D15
uint32_t hw_now(void);              // cycles of PM_HZ
void hw_feed(void);                 // watchdog
void hw_quiet(int on);              // no interrupts for the next 0.1 to 0.5 ms
void hw_burst(int write, uint32_t n);  // n back-to-back accesses by the EXMC with the firmware's timing

#ifdef __cplusplus
}
#endif
