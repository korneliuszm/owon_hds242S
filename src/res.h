// The three shared resources and every gate on them, in one place (review section 3): the record buffer (deep reads,
// decodes, long replies, a screen read-back's scratch, the Save key's write and its waveform record), the screen while something holds it, and
// the data flash. Who has each is still each module's own flag; the gates below are the only places they are combined.
#ifndef RES_H
#define RES_H

#include <stdbool.h>

// The record buffer
bool res_replying(void);         // a USB or USART0 reply is going out (it may stream from the record buffer)
bool res_usb_may_read(void);     // USB may take a command: no USART0 reply, no save
bool res_uart_may_read(void);    // USART0 may take a line: no USB reply, no save
bool res_save_may_start(void);   // the Save key: no reply, no screen read-back, no Self calibration
bool res_readback_may_start(void);  // DISP:DATA?: no save, no other read-back
bool res_record_may_read(void);  // a panel read of the stopped record: no reply, Self calibration, save or read-back
bool res_wave_may_read(void);    // a Save's waveform record (waves.c) into the buffer: as above, its own hold aside
bool res_decode_may_run(void);   // a decode (scope screen only, checked by the caller): no USART0 reply, no Self
                                 // calibration, no save, no read-back
bool res_acq_may_hold(void);     // a host may keep the acquisition paused on its record: no Self calibration or Auto Setup

// The screen
bool res_may_draw(void);  // the main loop may send a frame: no power box, read-back, USART0 reply or save

// The data flash (and the CPU stall a write costs)
bool res_flash_may_write(void);  // settings and loader slots: no reply, power box, Self calibration or flash work

#endif
