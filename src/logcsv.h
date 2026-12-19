// The text of the drive's CSV files (METERnnn.CSV, WAVnnnn.CSV), made line by line from the stored binary rows. Every line
// of a file has one width, so the drive finds any byte without an index: numbers in a fixed scientific form, and the
// meter's time right-aligned (leading blanks, which spreadsheets read as a number). Hardware-free (tests/test_logcsv.c).
#ifndef LOGCSV_H
#define LOGCSV_H

#include <stddef.h>
#include <stdint.h>

#include "meterfmt.h"

#define LOGCSV_OL 9.9e37f   // a value over range (SCPI's overflow)
#define LOGCSV_NONE 9.91e37f  // no reading at that time (SCPI's NaN)

// "+1.23456E+00" with DIGITS significant digits (2-7): DIGITS + 6 characters; LOGCSV_OL and LOGCSV_NONE as written,
// a non-finite value as LOGCSV_NONE. No terminating zero.
void logcsv_sci(char *out, float v, unsigned digits);

// The header line has its own length (CRLF included); the data lines after it one width each.
// METERnnn.CSV: "Time (s) from 2026-12-03 21:14:05,Value,Unit,Function" (the start, local time; "Time (s)" alone for
// a log started while no time was set), then a row a line: "      12.3,+1.23456E+00,V,DC V" (seconds, base units)
#define LOGCSV_METER_HEAD_MAX 56U
#define LOGCSV_METER_LINE 40U
unsigned logcsv_meter_head(char *out, uint32_t start_local);  // its length; START_LOCAL 0: no time
void logcsv_meter_line(char out[LOGCSV_METER_LINE], uint32_t tenths, enum meter_func f, float v);

// WAVnnnn.CSV: "Time (s),CH1 (V),CH2 (V)" (the channels stored), then a sample a line
#define LOGCSV_WAVE_HEAD_MAX 26U
#define LOGCSV_WAVE_LINE_MAX 39U
unsigned logcsv_wave_width(unsigned chmask);  // a line's bytes; chmask bit 0 CH1, bit 1 CH2 (not 0)
unsigned logcsv_wave_head(char *out, unsigned chmask);  // its length
void logcsv_wave_line(char *out, unsigned chmask, float t, const float volts[2]);

#endif
