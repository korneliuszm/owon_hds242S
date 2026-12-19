// The loader keeps USART0 for its own replies: lcd.c's log lines go nowhere.
#include "log.h"

void log_printf(const char *fmt, ...) { (void)fmt; }
