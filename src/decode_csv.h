// DEC:DATA?'s rows as OpenOSC writes them (docs/scpi.md "Serial decode"): one a frame or transaction, columns by name.
// Hardware-free (tests/test_decode_scpi.c).
#ifndef DECODE_CSV_H
#define DECODE_CSV_H

#include "decode_scpi.h"
#include "scpi.h"

unsigned decode_csv_rows(const struct dec_item *it, unsigned n, enum decode_proto p);
// Times from sample TRIG. Rows that no longer fit OUT are left out whole.
void decode_csv(scpi_out_t *out, const struct dec_item *it, unsigned n, enum decode_proto p, double rate_hz, int32_t trig);

#endif
