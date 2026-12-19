#include "uart_baud.h"

#include <string.h>

#include "scpi.h"

static bool blank(char c) { return c == ' ' || c == '\t'; }

// The next ':'-separated node of the header [*p, end), matched as an SCPI mnemonic
static bool node(const char **p, const char *end, const char *name) {
    const char *s = *p, *e = s;
    while (e < end && *e != ':') e++;
    if (!scpi_mnemonic_match(name, strlen(name), s, (size_t)(e - s))) return false;
    *p = e < end ? e + 1 : e;
    return true;
}

static char *put_uint(char *p, uint32_t v) {
    char tmp[10];
    int n = 0;
    do {
        tmp[n++] = (char)('0' + v % 10U);
        v /= 10U;
    } while (v);
    while (n) *p++ = tmp[--n];
    return p;
}

bool ub_line(const struct uart_stats *u, const char *line, size_t len, char *reply, size_t cap) {
    const char *p = line, *end = line + len;
    while (p < end && blank(*p)) p++;
    if (p < end && *p == ':') p++;
    const char *h = p;
    while (p < end && !blank(*p)) p++;
    if (p == h || p[-1] != '?') return false;  // not a query
    const char *hend = p - 1, *q = h;
    if (!node(&q, hend, "SYSTem") || !node(&q, hend, "UART") || q >= hend ||
        !scpi_mnemonic_match("BAUD", 4, q, (size_t)(hend - q)))
        return false;
    while (p < end && blank(*p)) p++;
    if (p != end || cap < 96) return false;  // no parameters
    const uint32_t v[] = {UART_LINK_BAUD, u->rx_n, u->bad_n, u->over_n, u->pauses, u->pause_ms_max, u->pause_timeouts};
    char *o = reply;
    for (size_t i = 0; i < sizeof v / sizeof v[0]; i++) {
        if (i) *o++ = ',';
        o = put_uint(o, v[i]);
    }
    *o = '\0';
    return true;
}
