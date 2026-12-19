// Which scope of the family this is, from the model string in the unit's record (+0x3C). Hardware-free.
// The boards that share the HDS25S's FPGA image and ADC: HDS25, HDS242, HDS252, HDS272, each with or without
// the S (generator). The 100 and 200 MHz models have another ADC and are not among them (docs/models.md).
#ifndef MODEL_H
#define MODEL_H

#include <stdbool.h>
#include <stdint.h>

struct model {
    char name[8];  // as in *IDN?: "HDS25S", "HDS242", ...
    bool known;    // the string is one of ours; else the rest is the HDS25S's
    bool gen;      // the generator is fitted
};

// The installers apply the same rule before they write (MODEL_RE in tools/re/mcuflash.py and flasher/src/swd/gd32.ts)
void model_parse(const uint8_t *rec, struct model *m);

#endif
