// V/div in microvolts at the BNC: the ten 1-2-5 steps (scope.h's ranges, 10 mV to 10 V) and, under our gateware, any
// value of 3 digits between them. A fine one is measured at the next coarser step and magnified on the screen
// (docs/gateware-firmware.md "Fine V/div"). Hardware-free (tests/test_vdiv.c).
#ifndef VDIV_H
#define VDIV_H

#include <stdbool.h>
#include <stdint.h>

#define VDIV_STEPS 10U
#define VDIV_UV_MIN 10000U
#define VDIV_UV_MAX 10000000U

uint32_t vdiv_step_uv(unsigned r);        // step r, 0 = 10 mV ... 9 = 10 V
unsigned vdiv_range(uint32_t uv);         // the step it is measured at: the finest not under it, so the ADC spans the screen
unsigned vdiv_nearest(uint32_t uv);       // the step nearest by ratio
uint32_t vdiv_round(uint32_t uv);         // to 3 significant digits, within the limits
uint32_t vdiv_fine_step(uint32_t uv, bool up);  // the next on the 1.0, 1.1 ... 9.9 grid of its decade; the same at a limit
const char *vdiv_name(uint64_t uv);       // "2.35V", "101mV", "1.2kV": at the probe tip, so to 10 kV; valid for 4 calls

// V/div and Fine in 12 bits, for the settings and references: 0 Fine off, 1-2700 on at that value, VDIV_CODE_STEP on
// at a step (which the range beside it names)
#define VDIV_CODE_STEP 0xFFFU
unsigned vdiv_code(bool fine, uint32_t uv);
uint32_t vdiv_of_code(unsigned code);     // microvolts; 0 where the code names none

#endif
