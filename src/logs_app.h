// The firmware's side of the logs (mlog.c, waves.c): the meter's readings into the meter log while it runs on the meter
// screen, and the stopped record into a waveform record with each scope screenshot. docs/internals.md "Meter log".
#ifndef LOGS_APP_H
#define LOGS_APP_H

#include <stdbool.h>
#include <stdint.h>

void logs_app_init(void);  // after the data flash is open (settings_init)
// The Save key's shot started on screen SCOPE: its record too, when the scope is stopped (not in roll mode)
void logs_app_saved(bool scope, uint32_t now);
// Every main-loop pass: the log stops off the meter screen, a pending record is dropped off the scope screen
void logs_app_poll(uint32_t now, bool scope_shown, bool meter_shown);

// The meter log's controls (Meter > Log, SYST:DMM:CONT LOGSTART, LOGINTERVAL)
bool logs_app_meter_log(void);
bool logs_app_set_meter_log(bool on, uint32_t now);  // false: no data flash
unsigned logs_app_interval(void);  // mlog.h's index
void logs_app_set_interval(unsigned i);  // for the next log
bool logs_app_take_message(char *buf, unsigned cap);  // "Log full", "Log failed": once, when a log ended by itself

#endif
