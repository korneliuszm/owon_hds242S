// Serial decoders on a captured record: UART, I2C, SPI, LIN, CAN (FD), Modbus, 1-Wire, MDIO, IR, WS2812. Hardware-free
// (tests/test_decode.c): they work on thresholded 1-bit traces, made from the deep read's samples by dig_threshold().
#ifndef DECODE_H
#define DECODE_H

#include <stdbool.h>
#include <stdint.h>

// --- digital traces ------------------------------------------------------------------------------------

struct dig {
    const uint8_t *bits;  // sample i is bit (i & 7) of bits[i >> 3]
    uint32_t n;
};

static inline int dig_at(const struct dig *d, uint32_t i) { return d->bits[i >> 3] >> (i & 7) & 1; }
uint32_t dig_find(const struct dig *d, uint32_t from, int level);  // first i >= from at level; n if none

#define DIG_MIN_SWING 6  // counts (0.24 div): less is taken as no signal

struct dig_level {
    int low, high;  // signal levels: the extremes after dropping n/2000 outliers at each end
    int lo, hi;     // switching thresholds: mid-level -/+ an eighth of the swing (at least 1 count)
};

// Levels and thresholds of a record; false if its swing is below DIG_MIN_SWING
bool dig_levels(const int8_t *s, uint32_t n, struct dig_level *lv);
// Comparator with hysteresis: goes high above hi, low below lo; invert flips the result.
// bits needs (n + 7) / 8 bytes.
void dig_threshold(const int8_t *s, uint32_t n, const struct dig_level *lv, bool invert, uint8_t *bits);
// Both over a record in pieces of whole bytes: its values counted (HIST zeroed first), the levels from N counts (1 or
// more), then each piece thresholded with the state the last one left (first: 1 above the middle)
void dig_count(const int8_t *s, uint32_t n, uint32_t hist[256]);
bool dig_hist_levels(const uint32_t hist[256], uint32_t n, struct dig_level *lv);
void dig_threshold_on(const int8_t *s, uint32_t n, const struct dig_level *lv, bool invert, uint8_t *bits, int *state);

// --- results -------------------------------------------------------------------------------------------

enum {
    DEC_F_FRAMING = 1U << 0,  // UART stop bit low; I2C/SPI byte cut short (START, STOP, gap or record end)
    DEC_F_PARITY = 1U << 1,   // UART parity wrong
    DEC_F_START = 1U << 2,    // I2C: a START (or repeated START) came before this byte
    DEC_F_STOP = 1U << 3,     // I2C: a STOP followed this byte
    DEC_F_ACK = 1U << 4,      // I2C: acknowledged (SDA low on the 9th clock)
    DEC_F_ADDR = 1U << 5,     // I2C: address byte (value holds address << 1 | R/W)
    DEC_F_READ = 1U << 6,     // I2C: address byte with R/W = 1
    DEC_F_EXT = 1U << 7,      // CAN: a 29-bit ID
    DEC_F_FD = 1U << 8,       // CAN: an FD frame (its ID and CRC items)
    DEC_F_BRS = 1U << 9,      // CAN FD: the data phase at the data rate
    DEC_F_CMD = 1U << 10,     // a command or function code (Modbus function, 1-Wire ROM command, IR command)
    DEC_F_GAP = 1U << 11,     // Modbus: over 1.5 characters of silence before this byte, inside a frame
};
#define DEC_F_DLC_SHIFT 12U  // CAN: the ID item's DLC in flags bits 12-15
#define DEC_F_DLC (15U << DEC_F_DLC_SHIFT)

struct dec_item {
    uint16_t start, end;  // record samples: first and last of the frame
    uint32_t value;       // a byte, or a CAN ID or CRC
    uint16_t flags;
};

struct dec_result {
    struct dec_item *item;
    uint16_t cap, n;
    bool overflow;  // more frames than cap: the rest were dropped
    uint32_t lost;  // the last dropped item's end (0: none)
    uint32_t keep;  // the caller's, kept by dec_reset: a full list first drops its items that end before this sample
    uint32_t good;  // CAN: frames read right to the end of their EOF, listed or dropped
    uint32_t cut;   // the first item's start a full list refused (0: none): it and all after it are missing
};

void dec_reset(struct dec_result *r);
// False: dropped. A push that made room has moved the items kept to the list's start.
bool dec_push(struct dec_result *r, uint32_t start, uint32_t end, uint32_t value, unsigned flags);

// --- UART ----------------------------------------------------------------------------------------------

enum uart_parity { UART_PARITY_NONE, UART_PARITY_ODD, UART_PARITY_EVEN };

struct uart_fmt {
    uint8_t bits;  // 5-8
    enum uart_parity parity;
    uint8_t stop;  // 1 or 2
};

struct uart_trial_stats {
    uint16_t full, valid, framing, parity, cut, edges;
    uint8_t bytes[12];
};
void uart_trial(const struct dig *d, float spb, const struct uart_fmt *f, struct uart_trial_stats *stats);

#define UART_MIN_SPB 4.0f  // samples per bit below which uart_decode() refuses (tests: 4 decodes cleanly)

// Frames of an idle-high trace (invert before if the line idles low), spb samples per bit
int uart_decode(const struct dig *d, float spb, const struct uart_fmt *f, struct dec_result *r);
// Samples per bit from the shortest pulses, refined over all pulses; 0 if none found
float uart_bit_samples(const struct dig *d);
// Nearest standard baud rate within 3 %, else the rounded estimate
uint32_t uart_snap_baud(float baud);
// Level of bit k (0: start) of a frame whose start edge is at t0: majority over the bit's middle third
int uart_bit(const struct dig *d, float t0, float spb, int k);

// --- LIN -----------------------------------------------------------------------------------------------

// Per frame: a break (11 nominal bits low or more), SYNC 0x55 (its bit time, within 15 % of spb, reads the rest),
// then 8N1 bytes: the protected ID (DEC_F_ADDR, value the whole PID; DEC_F_PARITY: its parity bits wrong), data,
// and the checksum (DEC_F_STOP; DEC_F_PARITY: wrong). DEC_F_FRAMING: a stop bit low, a SYNC out of tolerance or a
// response shorter than its length. SYNC itself is not an item.
struct lin_cfg {
    uint8_t len[64];  // data bytes per ID, 1-8; 0: unknown, so a response of 2-9 bytes ends in its checksum
    bool classic;     // checksum over the data alone; else enhanced (PID too), but IDs 0x3C/0x3D are always classic
};

#define LIN_BREAK_BITS 11U
uint8_t lin_pid(uint8_t id);  // the protected ID: id (0-63) with its two parity bits
int lin_decode(const struct dig *d, float spb, const struct lin_cfg *c, struct dec_result *r);

// --- I2C -----------------------------------------------------------------------------------------------

int i2c_decode(const struct dig *sda, const struct dig *scl, struct dec_result *r);

// --- Modbus RTU ------------------------------------------------------------------------------------------

// UART bytes (uart_decode's, in place) grouped into frames by 3.5 characters of silence (1750 us above 19200 baud):
// the address (DEC_F_ADDR), the function (DEC_F_CMD), the data, and the CRC-16 as one item (DEC_F_STOP, value low
// byte first as sent; DEC_F_PARITY: wrong). A frame needs the silence before it (the record's start counts); bytes
// after less are dropped. One cut by the record's end, or by a full list's, has no CRC item. spus: samples per microsecond.
// Per-item diagnostics for CRC bytes, before merging UART parity with CRC for DEC:DATA?.
enum { MB_CRC_PARITY = 1, MB_CRC_GAP = 2 };
void modbus_frames_meta(struct dec_result *r, uint32_t n, float spb, const struct uart_fmt *f, uint32_t baud, float spus, uint8_t *detail);
void modbus_frames(struct dec_result *r, uint32_t n, float spb, const struct uart_fmt *f, uint32_t baud, float spus);
uint16_t modbus_crc(uint16_t crc, uint8_t b);

// --- 1-Wire --------------------------------------------------------------------------------------------

// Standard speed on an idle-high trace, spus samples per microsecond: a reset (low >= 480 us) is an item (DEC_F_START;
// DEC_F_ACK: a presence pulse answered within 300 us); then bytes of 8 slots LSB first, a slot low up to 15 us a 1 and
// up to 120 us a 0 (longer, or slots under 60 us apart: DEC_F_FRAMING). The first byte after a reset is the ROM command
// (DEC_F_CMD); after Read ROM (33h) or Match ROM (55h) the 8th byte is the ROM code's CRC-8 (DEC_F_STOP; DEC_F_PARITY:
// wrong). Slots before the record's first reset are skipped. -1 when 15 us are under ONEWIRE_MIN_SAMPLES samples.
#define ONEWIRE_MIN_SAMPLES 4.0f
int onewire_decode(const struct dig *d, float spus, struct dec_result *r);
uint8_t onewire_crc(uint8_t crc, uint8_t b);

// --- MDIO ----------------------------------------------------------------------------------------------

// Clause 22 frames on MDC and MDIO (read at the sample before MDC's rising edge; idle high): a 0 after at least one idle 1 starts one.
// Two items a frame: the header (value PHY | register << 8 | op << 16; DEC_F_ADDR; DEC_F_READ: op 1x; DEC_F_EXT: start
// bits 00, a clause 45 frame read by position) and the 16 data bits (DEC_F_STOP; DEC_F_ACK: a read's turnaround
// answered by the PHY, always on a write; DEC_F_FRAMING: op 00/11 or a write's turnaround not 10). A frame cut by the
// record's end: one header item with DEC_F_FRAMING. -1 when an MDC half period is under MDIO_MIN_HALF samples.
#define MDIO_MIN_HALF 2U
int mdio_decode(const struct dig *mdc, const struct dig *mdio, struct dec_result *r);

// --- IR remote -----------------------------------------------------------------------------------------

// A receiver module's output (idle high, low during a burst), spus samples per microsecond: NEC, RC-5 and RC-6 told
// apart by the first burst after an idle line (as OpenOSC's ir.cpp). Two items a frame: the header (DEC_F_START; value
// the kind IR_* in bits 0-3, the toggle bit 8, RC-6's mode bits 12-14, the data bits 16-21) and the data (DEC_F_STOP):
// NEC the 32 bits as received LSB first (DEC_F_PARITY: command check failed; DEC_F_EXT: a 16-bit address), RC-5
// address << 8 | command (DEC_F_EXT: command bit 6 from S2), RC-6 the data bits (mode 0: address << 8 | command;
// DEC_F_EXT: another mode). The data item's flags carry their kind (IR_KIND_SHIFT: 0 NEC, 1 a short NEC frame, 2
// RC-5, 3 RC-6) and, for raw bytes (short NEC, RC-6), their count less one (IR_BYTES_SHIFT; the value left-aligned
// in them, a short NEC frame's first byte at the top). NEC's repeat frame and a leader cut by the record's end: the header alone. DEC_F_FRAMING:
// timing outside +-25 %, a short frame or one cut. Bursts outside any frame are skipped. -1 when a 560 us burst is
// under IR_MIN_SAMPLES samples.
enum { IR_NEC, IR_REPEAT, IR_RC5, IR_RC6 };
#define IR_MIN_SAMPLES 4.0f
#define IR_KIND_SHIFT 12U
#define IR_BYTES_SHIFT 14U
int ir_decode(const struct dig *d, float spus, struct dec_result *r);

// --- WS2812 --------------------------------------------------------------------------------------------

// DIN, idle low, spus samples per microsecond: a bit is a 1 when high 0.6 us or more, 24 bits MSB first a LED (green,
// red, blue); a low of 50 us or more is a reset, and the next bit is LED 1's first (bits before the record's first
// reset are skipped). One item a LED: value G << 16 | R << 8 | B, its number in the cycle in bits 24-31 (255 at
// most). DEC_F_FRAMING: a high time outside 0.25-0.95 us, a bit outside 0.65-1.85 us, or a LED short of 24 bits
// (its bits left-aligned); DEC_F_PARITY: a high time between the codes (0.55-0.65 us). -1 when 0.4 us are under
// WS2812_MIN_SAMPLES samples.
#define WS2812_MIN_SAMPLES 2.0f
int ws2812_decode(const struct dig *d, float spus, struct dec_result *r);

// --- CAN -----------------------------------------------------------------------------------------------

// A trace with dominant low (a transceiver's RXD; CANH - CANL inverted), spb samples per bit, sampled at sp
// (0.1-0.9) of each bit and resynchronised on every edge; an FD frame with BRS at dspb and dsp from BRS's sample point
// to the CRC delimiter's. Per frame: the ID (DEC_F_ADDR; DEC_F_EXT 29 bits; DEC_F_READ a remote frame; DEC_F_FD and
// DEC_F_BRS; the DLC in DEC_F_DLC), the data bytes, and the CRC (DEC_F_STOP; DEC_F_FD; DEC_F_PARITY: it or FD's stuff
// count doesn't match; DEC_F_ACK: acknowledged). DEC_F_FRAMING: a stuff or form error, or a data phase under
// CAN_MIN_SPB (the frame ends there). A frame starts only after 7 recessive bits, so one cut by the record's start
// is skipped. dec_result.good counts the frames without an error whose EOF (7 recessive bits) is there too: a list of
// cap 0 asks whether a line reads as CAN at all.
#define CAN_MIN_SPB 4.0f
struct can_cfg {
    float spb, sp, dspb, dsp;
};
int can_decode(const struct dig *d, const struct can_cfg *c, struct dec_result *r);
uint32_t can_snap_rate(float rate);  // nearest usual CAN bit rate within 3 %, else rounded (detect: uart_bit_samples)

// --- SPI -----------------------------------------------------------------------------------------------

struct spi_cfg {
    uint8_t mode;  // 0-3: CPOL = bit 1, CPHA = bit 0; data is taken on the rising clock in modes 0 and 3
    bool lsb_first;
    uint8_t bits;  // per word, 1-8
};

// No chip select: a word starts at the first clock edge after a gap of more than 2.5 clock periods
int spi_decode(const struct dig *clk, const struct dig *data, const struct spi_cfg *c, struct dec_result *r);

// --- screen --------------------------------------------------------------------------------------------

struct dec_label {
    uint16_t x0, x1;  // columns, 0 .. columns - 1, clipped to the window
    uint32_t value;
    uint16_t flags;
    bool cut_left, cut_right;  // the frame continues outside the window
};

// Frames overlapping the window: column c shows samples start + c * step .. + step - 1
unsigned dec_visible(const struct dec_result *r, int32_t start, uint32_t step, uint32_t columns,
                     struct dec_label *out, unsigned max);
// The same with both in 1/65536 sample: our gateware's columns, and interpolated ones, aren't whole samples
unsigned dec_visible16(const struct dec_result *r, int64_t start, uint32_t step, uint32_t columns,
                       struct dec_label *out, unsigned max);

#endif
