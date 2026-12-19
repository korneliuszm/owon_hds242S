// Stock's rate and trigger-level text, for tests that compare with stock's tables.
#ifndef STOCK_FMT_H
#define STOCK_FMT_H

#include "scpi.h"

void stock_rate(scpi_out_t *out, double sa_s);    // "25MSa/s", "62.5MSa/s", "500KSa/s", "0.025Sa/s"
void stock_level(scpi_out_t *out, long long uv);  // microvolts: "2.80mV", "480mV", "1.40V"

#endif
