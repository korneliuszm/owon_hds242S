// Our decode commands (docs/scpi.md "Serial decode"), and the
// decode results for the screen. Captures go through deepread.c; decoding is src/decode/.
#ifndef DECODE_SCPI_H
#define DECODE_SCPI_H

#include <stddef.h>
#include <stdint.h>

#include "decode/decode.h"

// Frames kept per capture, from the record's start (UART at 4 samples a bit fits 200 in 8000; a longer record more)
#define DECODE_MAX 200U

// The order is the menu's and the settings record's: append only. RS-232 is UART decoded inverted (TIA-232);
// RS-485 is UART on CH1 - CH2, or on a receiver's output on the UART source channel. LIN shares UART's source and baud.
// CAN reads a transceiver's RXD on that channel or CANH (CH1) - CANL (CH2), at its own bit rate. Modbus RTU is UART's
// framing and baud on RS-485's input and polarity. 1-Wire, IR and WS2812 read the UART source channel by their own timing;
// MDIO has MDC there and MDIO on the other channel.
enum decode_proto {
    DECODE_OFF, DECODE_UART, DECODE_I2C, DECODE_SPI, DECODE_RS232, DECODE_RS485, DECODE_LIN, DECODE_CAN, DECODE_MODBUS,
    DECODE_ONEWIRE, DECODE_MDIO, DECODE_IR, DECODE_WS2812, DECODE_PROTOS
};
static inline int decode_is_uart(enum decode_proto p) { return p == DECODE_UART || p == DECODE_RS232 || p == DECODE_RS485; }
static inline int decode_has_baud(enum decode_proto p) {
    return decode_is_uart(p) || p == DECODE_LIN || p == DECODE_CAN || p == DECODE_MODBUS;
}
// One line read by the protocol's own timing: no baud
static inline int decode_single(enum decode_proto p) {
    return p == DECODE_ONEWIRE || p == DECODE_IR || p == DECODE_WS2812;
}
static inline int decode_has_input(enum decode_proto p) {  // CH1 - CH2 or one channel
    return p == DECODE_RS485 || p == DECODE_CAN || p == DECODE_MODBUS;
}
enum decode_state { DECODE_NONE, DECODE_OK, DECODE_NOSIGNAL, DECODE_TIMEOUT, DECODE_SLOW, DECODE_BUSY };

struct decode_status {
    enum decode_proto proto;
    enum decode_state state;
    double rate_hz;          // record's sample rate
    uint32_t len;            // and length
    int32_t trig;            // the trigger's record sample, when TRIG_KNOWN (not in roll mode)
    bool trig_known;
    uint32_t baud;           // UART baud used (detected or set)
    bool inverted;           // CAN: read with the input the other way round (run_can)
    struct dig_level lv[2];  // per decoded channel, in the order the protocol takes them
    uint32_t captures;
};

#include <stdbool.h>

void decode_scpi_register(void);  // from osc_scpi_register()
// ALLOWED false: deep_buffer() is lent out, so captures fail (BUSY) and DEC:DATA? answers NAN
void decode_scpi_gate(bool (*allowed)(void));
bool decode_scpi_ready(void);  // the record buffer may be used now (zoyi_scpi.c's waveform commands ask the same)

// Captures and decodes with the protocol last chosen (:DECode:PROTocol or a :DECode:<proto>? query).
// Returns the frame count, or -1 (status says why). Skips while a USB reply is still sent from the buffer.
int decode_capture(void);
void decode_status(struct decode_status *s);

// What each successful capture hands on, for the decode log (dlog_app.c): the items as decoded (a Modbus capture's already
// grouped into frames), the UART bytes there were before that grouping (RAW; else N), the record's length in samples
// and its stamps (deep_set_clock's: the read began, the FPGA's record was ready). RUNNING: the acquisition runs, so the
// record is a new one (a stopped scope decodes the same record again).
struct decode_tap {
    enum decode_proto proto;
    const struct dec_item *item;
    unsigned n, raw;
    uint32_t samples, baud, start_us, ready_us;
    double rate_hz;
    struct uart_fmt fmt;
    bool running;
    bool overflow;
    const uint8_t *crc_detail;
};
void decode_set_tap(void (*tap)(const struct decode_tap *));

// The last capture's frames (0 unless it decoded with the present protocol), and one as DEC:DATA?'s text column
unsigned decode_items(const struct dec_item **items);
void decode_item_text(char *out, size_t cap, const struct dec_item *it, enum decode_proto p);
void decode_label_text(char *out, size_t cap, const struct dec_label *l, enum decode_proto p);  // the strip's short form

// The last capture's frames in the screen's columns (0-299 of the applied timebase's window)
unsigned decode_labels(struct dec_label *out, unsigned max);

// Settings shared with the :DECode commands, for the scope's Decode menu
enum decode_proto decode_proto(void);
void decode_set_proto(enum decode_proto p);
enum decode_radix { DECODE_HEX, DECODE_ASCII, DECODE_DEC };  // UART, RS-232, RS-485 data on screen and in DEC:DATA?
enum decode_radix decode_radix(void);
void decode_set_radix(enum decode_radix r);
uint32_t decode_baud(void);  // 0: detect; CAN's bit rate while CAN is chosen, else UART's (LIN's) baud
void decode_set_baud(uint32_t baud);
int decode_source(void);  // the protocol's own line: UART data, I2C SDA, SPI clock (the other line on the other channel)
void decode_set_source(int ch);
void decode_uart_format(struct uart_fmt *f);  // the UART data format in use (Modbus and RS-485 take it too)
bool decode_modbus_inv(void);
int decode_sda(void);     // I2C's, whatever the protocol: the I2C trigger's too (sertrig.c)
void decode_set_sda(int ch);
bool decode_rx(void);  // RS-485, CAN or Modbus from one channel (an RO or RXD pin, decode_source()); else CH1 - CH2
void decode_set_rx(bool rx);
// Both inputs and both rates as at power-on: the settings record, and so its defaults, holds the chosen protocol's only
void decode_defaults(void);
// UART's line as the UART trigger takes it (scope.h), seen on trigger source CH: the rate set, or with Auto the one last
// detected (0: none yet). RS-232 idles low; RS-485 and Modbus have their own polarity, LIN is 8N1
struct scope_serial_line;
void decode_serial_line(struct scope_serial_line *l, int ch);
bool decode_serial_auto(void);  // its rate is Auto's

#endif
