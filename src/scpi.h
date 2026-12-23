// SCPI command parser: one line per call, case-insensitive mnemonics. Pure C, no hardware: host-tested
// (tests/test_scpi.c). Transport-independent; usb.c feeds it lines and sends the replies.
#ifndef SCPI_H
#define SCPI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef SCPI_MAX_TABLES
#define SCPI_MAX_TABLES 12   // registered command tables (stock registers 122 nodes, a tree; ours are leaves)
#endif  // the main image defines 20 (21 on V12) (CMakeLists.txt): the loaders' scpi.c must stay as it is
#define SCPI_LINE_MAX 256    // longest command line, without its '\n'
#define SCPI_MAX_SUFFIX 4    // numeric suffixes per header (":CH2:..." -> 2)
#define SCPI_ERR_QUEUE 8

// SCPI error numbers (SCPI-99 vol. 2, chapter 21) returned by handlers and queued for :SYSTem:ERRor?
enum {
    SCPI_OK = 0,
    SCPI_ERR_DATA_TYPE = -104,
    SCPI_ERR_PARAM_NOT_ALLOWED = -108,
    SCPI_ERR_MISSING_PARAM = -109,
    SCPI_ERR_UNDEFINED_HEADER = -113,
    SCPI_ERR_EXEC = -200,
    SCPI_ERR_TOO_MUCH_DATA = -223,
    SCPI_ERR_ILLEGAL_VALUE = -224,
    SCPI_ERR_QUEUE_OVERFLOW = -350,
    SCPI_ERR_INPUT_OVERRUN = -363,
};

// A reply: text in buf, then optionally ext (zero-copy binary data, which must stay valid until sent).
typedef struct {
    char *buf;
    size_t cap, len;
    const uint8_t *ext;
    size_t ext_len;
    bool raw;       // no '\n' at the end (binary pieces, e.g. screenshot data)
    bool tail_nl;   // send '\n' after ext (set by scpi_execute for IEEE blocks)
    bool overflow;  // buf was too small: the reply is replaced by "error"
    // Optional, for binary replies longer than RAM: ext is the first piece; the transport calls this for the
    // next (contract in usb.c, stream_refill). Called with (NULL, 0, NULL) when the reply is dropped.
    size_t (*more)(const uint8_t *rest, size_t rest_n, const uint8_t **next);
} scpi_out_t;

typedef struct {
    int suffix[SCPI_MAX_SUFFIX];  // numeric suffixes in pattern order; 1 where the command left it out
    int nsuffix;
    const char *params;  // text after the header, blanks trimmed, NUL-terminated ("" if none)
    void *ctx;           // as registered
} scpi_req_t;

typedef int (*scpi_set_fn)(const scpi_req_t *req);
typedef int (*scpi_query_fn)(const scpi_req_t *req, scpi_out_t *out);

// serial and version are kept by pointer and appear in *IDN? as FreeHDS,<model>,<serial>,<version> (the loader: HDS25S).
void scpi_init(const char *serial, const char *version);
// The *IDN? text, for links that answer it without the parser (log.c on USART0): the same on every link
size_t scpi_idn(char *buf, size_t cap);
// SYST:CAP?'s OPENOSC=: the OpenOSC command level we answer, which the owner's panel fork gates features on
// (not our version). Raising it is the owner's call.
#define OPENOSC_LEVEL "0.23.7"

// pattern: ":HORizontal:SCALe", "*TRG", ":CH#:SCALe" ('#' = numeric suffix). Upper case marks the short form;
// a command node matches any prefix of the long form at least as long as the short form, in any case.
typedef struct {
    const char *pattern;
    scpi_set_fn set;
    scpi_query_fn query;
    void *ctx;
} scpi_cmd_t;

// Tables stay in flash and are kept by pointer; matched in registration order, the first hit wins
bool scpi_register_table(const scpi_cmd_t *table, size_t n);
#ifdef FLASH_FOR_APP
// The same table once more, its commands named with PREFIX ("DMM:") in front: the same handlers, so the same refusals
bool scpi_register_prefixed(const char *prefix, const scpi_cmd_t *table, size_t n);
// FN runs before every set command that matched, with its pattern (zoyi_scpi.c: a setting ends the record lease)
void scpi_before_set(void (*fn)(const char *pattern));
void scpi_set_model(const char *name);  // kept by pointer; HDS25S until set (model.h)
#endif
#define SCPI_REGISTER(table) scpi_register_table(table, sizeof(table) / sizeof((table)[0]))

// Runs one line (no '\n' needed; a trailing '\r' is ignored), ';'-separated commands each from the root.
// Returns true when out holds a reply to send. Unknown or failed queries reply "error" (as stock under :DMM).
// LINE is parsed in place: writable for len + 1 bytes, changed (usb.c passes its receive buffer).
bool scpi_execute(char *line, size_t len, scpi_out_t *out);
uint32_t scpi_lines(void);  // lines run so far (activity for auto-off)

int scpi_error_pop(void);  // oldest queued error, 0 when none
void scpi_error_push(int code);  // also sets the class's bit in the event status register

// IEEE 488.2's event status register (*ESR?) and status byte (*STB?), as OpenOSC keeps them
#define SCPI_ESR_OPC 0x01U  // *OPC
#define SCPI_ESR_QYE 0x04U  // query error, -4xx
#define SCPI_ESR_DDE 0x08U  // device-specific error, -3xx and any other code
#define SCPI_ESR_EXE 0x10U  // execution error, -2xx
#define SCPI_ESR_CME 0x20U  // command error, -1xx
#define SCPI_STB_EAV 0x04U  // the error queue is not empty
#define SCPI_STB_ESB 0x20U  // an event bit that ESE enables is set
uint8_t scpi_esr_take(void);       // the register, cleared by the read
uint8_t scpi_stb(uint8_t ese);     // the status byte for the enable mask ESE

// Reply helpers; text goes to buf, setting overflow when it doesn't fit.
void scpi_out_bytes(scpi_out_t *out, const void *data, size_t n);
void scpi_out_str(scpi_out_t *out, const char *s);
void scpi_out_int(scpi_out_t *out, long v);
void scpi_out_sci(scpi_out_t *out, double v, int digits);  // as printf "%.*e"; NaN -> 9.91e+37 (SCPI)
void scpi_out_block(scpi_out_t *out, const void *data, size_t n);       // IEEE 488.2 "#<d><len>" + data

// Parameter helpers. scpi_param_next() copies the next comma-separated parameter (quotes removed) to tok.
bool scpi_param_next(const char **p, char *tok, size_t cap);
bool scpi_param_long(const char *tok, long *v);
bool scpi_param_number(const char *tok, double *v, const char **unit);  // unit: the text after the number
bool scpi_param_bool(const char *tok, bool *v);                          // ON|OFF|1|0
int scpi_param_choice(const char *tok, const char *const *choices);      // NULL-terminated list, -1 if none
bool scpi_mnemonic_match(const char *node, size_t node_len, const char *tok, size_t tok_len);

#endif
