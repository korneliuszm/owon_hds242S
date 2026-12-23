// The trigger level as the settings record keeps it: 16 bits that held whole mV at the probe tip (+-10 V), which a
// level past 10 V (10 V/div, or a 10X or 100X probe) overflowed and made the whole record invalid at the next boot.
// Now a count of the source's V/div, as the level really is: SL_COUNTS + counts. Records written before hold mV
// (|v| <= 10000), never SL_COUNTS or more, so both load. Hardware-free, host-tested.
#ifndef SETTINGS_LEVEL_H
#define SETTINGS_LEVEL_H

#include <stdbool.h>
#include <stdint.h>

#define SL_COUNTS 0x4000  // 16384: above every old mV value
#define SL_ZERO (SL_COUNTS + 128)

int16_t settings_level_pack(int64_t level_uv, long tip_vdiv_mv);   // level at the tip, V/div at the tip
int16_t settings_level_far(int64_t level_uv, long tip_vdiv_mv);    // counts past +-100, up to +-200 (8 div); 0 within
int64_t settings_level_unpack(int16_t v, long tip_vdiv_mv);         // microvolts at the tip
bool settings_level_valid(int16_t v);                                // old mV within +-10 V, or counts within +-100

#endif
