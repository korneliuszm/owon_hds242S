// The generator's SCPI commands in OpenOSC's names (docs/scpi.md "Generator").
#ifndef GEN_SCPI_H
#define GEN_SCPI_H

#include "scpi_chan.h"

void gen_scpi_register(void);
extern const struct chan_block_cmd gen_scpi_arb_block;  // SOURce:ARBitrary:DATA's block, for chan_block_cmd()

#endif
