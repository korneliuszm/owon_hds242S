// The decode log as the scope uses it: starts and stops dlog.c, takes every capture's frames from the decoder
// (decode_set_tap), programs the log's flash while the FPGA records, and answers :DECode:LOG (docs/scpi.md "Decode log").
#ifndef DLOG_APP_H
#define DLOG_APP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void dlog_app_init(void);  // after settings_init (the data flash is open) and decode_scpi_register
void dlog_app_poll(uint32_t now_ms);  // every main-loop pass
void dlog_app_register(void);         // the SCPI commands, from osc_scpi_register()
bool dlog_app_on(void);               // a log runs
// Starts a log with the decoder's present protocol and format (false: the decoder is off, or the flash is not ready), or
// stops the running one
bool dlog_app_set(bool on, uint32_t now_ms);
// A short text for the screen: "REC 1234" (frames kept), "REC FULL" ...; "" when no log runs
void dlog_app_text(char *out, size_t cap);

#endif
