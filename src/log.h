// Debug log: lines wait in RAM (hardware-free, main context only) and go out over USART0 (uart_scpi.c) as the
// reply to "LOG?", or over USB with :DEBug:LOG?.
#ifndef LOG_H
#define LOG_H

#include <stdbool.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

// Formats %d %i %u %x %X %c %s %% (flags 0 and -, width, l); adds uptime in ms and "\r\n". A line that doesn't
// fit the buffer is dropped and counted.
// Returns the bytes written, without a terminating NUL.
// log_format with the arguments already started
size_t log_vformat(char *buf, size_t cap, const char *f, va_list ap);
size_t log_format(char *buf, size_t cap, const char *f, ...) __attribute__((format(printf, 3, 4)));
void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// Takes up to cap waiting bytes (whole ring: 2 KiB), as "LOG?" would send them; *lost: lines dropped since the
// last report.
size_t log_take(char *dst, size_t cap, uint32_t *lost);

// "LOG?" on USART0 is a dump of what waits at its start: begin, read to the end (0), then the trailer text
// "LOG END <bytes> <dropped lines>" (no line end), which also counts the drops as reported.
void log_dump_begin(void);
size_t log_dump_read(uint8_t *dst, size_t cap);
size_t log_dump_trailer(char *dst, size_t cap);

// A look at the ring's lines whether or not a reader took them: whole lines, oldest first, as they are now. The view is two
// positions; bytes the ring has overwritten since read as spaces (LOG.TXT of the USB drive, usb_files.c).
struct log_view {
    uint32_t from, to;
};
void log_view(struct log_view *v);
uint32_t log_view_read(const struct log_view *v, uint32_t off, uint8_t *dst, uint32_t n);  // bytes made, 0 past the end

#endif
