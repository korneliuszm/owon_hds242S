// The UART trigger (our gateware, FEATURES bit 10; docs/scpi.md "UART trigger"): the line's format as the decoder has
// it, given to the trigger, and its commands. The settings are scope.c's (struct scope_serial).
#ifndef SERTRIG_H
#define SERTRIG_H

void sertrig_poll(void);           // every main-loop pass: DEC:UART:* or the detected baud rate may have changed
void sertrig_scpi_register(void);  // :SBUS1:UART:TRIGger:*

#endif
