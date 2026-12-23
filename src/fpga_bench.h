// Bench checks on FreeHDS's own gateware (docs/gateware-bench.md stages 2 and 4), refused under any other: a bus test
// at full speed, and narrow holds on the ADC clock's phase and edges and a channel's position, each given back to
// the scope's own value at the end, when the scope writes it itself, or after FPGA_BENCH_IDLE_MS without a command.
#ifndef FPGA_BENCH_H
#define FPGA_BENCH_H

#include <stdbool.h>
#include <stdint.h>

#define FPGA_BENCH_BUS_MAX 2000000U  // accesses a run: about half a second with the main loop held
#define FPGA_BENCH_POS_MAX 30000U    // FE_POS: clocks of its 30,000 period high
#define FPGA_BENCH_IDLE_MS 60000U

enum fpga_bench_r { FB_OK, FB_NOT_OURS, FB_BAD };

struct fpga_bus_result {
    uint32_t accesses, errors, ms;
    int32_t first;          // the first failing access's number, -1 for none
    uint8_t reg;            // its register, the value it should have read and the one it read
    uint16_t want, got;
};

bool fpga_bench_ours(void);  // the scope runs our backend and the FPGA answers our IDs now
bool fpga_bench_full_map(void);  // and it is the full image, of the map this build drives
// n accesses (rounded up to whole rounds of four): ~p then p to SCRATCH, ID0 or ID1, SCRATCH back; walking ones and
// zeros, then xorshift from seed. SCRATCH keeps its value
enum fpga_bench_r fpga_bench_bus(uint32_t n, uint32_t seed, struct fpga_bus_result *r);

enum fpga_bench_r fpga_bench_phase(unsigned phase);          // ADC_PHASE 0-63
enum fpga_bench_r fpga_bench_edges(unsigned a, unsigned b);  // each 0 rising, 1 falling (ADC_CLOCK bits 2, 3)
enum fpga_bench_r fpga_bench_pos(int ch, unsigned value);    // FE_POS of channel 1 or 2, 0-FPGA_BENCH_POS_MAX
void fpga_bench_end(void);                                   // everything back to the scope's values
void fpga_bench_touch(void);                                 // a bench query: the idle time starts again

#define FB_HELD_POS1 1U
#define FB_HELD_POS2 2U
#define FB_HELD_PHASE 4U
#define FB_HELD_EDGES 8U
unsigned fpga_bench_held(void);
unsigned fpga_bench_scope_pos(int ch);  // the value the scope gives FE_POS of a channel

#endif
