// The UART and I2C triggers (our gateware, FEATURES bits 10 and 13; docs/scpi.md): the line's format and SDA's channel as
// the decoder has them, given to the trigger, and the commands. The settings are scope.c's (struct scope_serial, scope_i2c).
#ifndef SERTRIG_H
#define SERTRIG_H

void sertrig_poll(void);           // every main-loop pass: DEC:UART:*, DEC:I2C:SDA or the detected baud rate may have changed
void sertrig_scpi_register(void);  // :TRIGger:UART:*, :TRIGger:I2C:*

#endif
