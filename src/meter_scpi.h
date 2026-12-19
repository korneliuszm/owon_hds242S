// Stock's :DMM commands on meter.c (names and replies from Tools-Bench hds25s/docs/protocol.md and stock's
// handlers, cited in meter_scpi.c), so Tools-Bench hds.py dmm works. Registered in every mode; changes are
// refused off the meter screen (meter.c). Host-tested with a fake meter.
#ifndef METER_SCPI_H
#define METER_SCPI_H

void meter_scpi_register(void);

#endif
