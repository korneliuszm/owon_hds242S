// decode_csv.c: DEC:DATA?'s rows as OpenOSC writes them, one protocol after the other
#include <stdio.h>
#include <string.h>

#include "decode_csv.h"
#include "deepread.h"

static int failures;
#define CHECK(c) do { if (!(c)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

static const char *rows(enum decode_proto p, const struct dec_item *it, unsigned n, size_t cap) {  // without the header
    static char buf[9000];
    scpi_out_t o = {.buf = buf, .cap = cap};
    decode_csv(&o, it, n, p, 1000, 100);  // 1 ms a sample, the trigger at sample 100
    buf[o.len] = 0;
    CHECK(!o.overflow);
    const char *r = strstr(buf, "\r\n");
    CHECK(r && !strncmp(buf, "start_s,kind,flags,", 19));
    if (!r) return "";
    // as many cells in every row as the header names (the test's texts hold no comma)
    unsigned cols = 0, c = 0, lines = 0;
    for (const char *q = buf; q < r; q++) cols += *q == ',';
    for (const char *q = r + 2; *q; q++) {
        c += *q == ',';
        if (*q == '\n') {
            CHECK(c == cols);
            c = 0;
            lines++;
        }
    }
    if (cap > DEEP_LEN) CHECK(lines == decode_csv_rows(it, n, p));
    return r + 2;
}

static void check(int line, enum decode_proto p, const char *want, const struct dec_item *it, unsigned n) {
    const char *got = rows(p, it, n, 8999);
    if (strcmp(got, want)) {
        printf("%s:%d: got\n%swant\n%s", __FILE__, line, got, want);
        failures++;
    }
}
#define ROWS(p, want, ...) do { \
        const struct dec_item its[] = {__VA_ARGS__}; \
        check(__LINE__, p, want, its, sizeof its / sizeof its[0]); \
    } while (0)
#define T0 "0.00000e+00,"

int main(void) {
    // UART: bytes close together share a row; a faulty one and one after a pause stand alone
    ROWS(DECODE_UART,
         T0 "uart_data,,48 22 0A,\"H\"\"\\x0A\"\r\n"
         "3.00000e-02,uart_data,PARITY,69,\"i\"\r\n"
         "9.00000e-02,uart_data,,5C,\"\\\\\"\r\n",
         {100, 109, 0x48, 0}, {110, 119, 0x22, 0}, {120, 129, 0x0A, 0}, {130, 139, 0x69, DEC_F_PARITY}, {190, 199, 0x5C, 0});
    ROWS(DECODE_SPI,
         "-1.00000e-01,spi_frame,,01 02\r\n"
         "-8.00000e-02,spi_frame,CUT,03\r\n",
         {0, 9, 1, 0}, {10, 19, 2, 0}, {20, 24, 3, DEC_F_FRAMING});
    // I2C: a write, a repeated start's read ending in the master's NACK, nobody there, a byte without its START
    ROWS(DECODE_I2C,
         T0 "i2c_transaction,,50,W,12,ack,\r\n"
         "2.00000e-02,i2c_transaction,,50,R,34 56,read_end_nak,P\r\n"
         "6.00000e-02,i2c_transaction,NO_ACK,2A,W,,addr_nak,P\r\n"
         "7.00000e-02,i2c_fragment,,,,77,,\r\n",
         {100, 109, 0xA0, DEC_F_START | DEC_F_ADDR | DEC_F_ACK}, {110, 119, 0x12, DEC_F_ACK},
         {120, 129, 0xA1, DEC_F_START | DEC_F_ADDR | DEC_F_READ | DEC_F_ACK}, {130, 139, 0x34, DEC_F_ACK},
         {140, 149, 0x56, DEC_F_STOP}, {160, 169, 0x54, DEC_F_START | DEC_F_ADDR | DEC_F_STOP}, {170, 179, 0x77, DEC_F_ACK});
    ROWS(DECODE_LIN,
         T0 "lin_frame,CHECK_FAILED,12,48 69,failed,BB,\r\n"
         "4.00000e-02,lin_frame,NO_ACK,13,,not_checked,,no_response\r\n",
         {100, 109, 0x92, DEC_F_ADDR}, {110, 119, 0x48, 0}, {120, 129, 0x69, 0}, {130, 139, 0xBB, DEC_F_STOP | DEC_F_PARITY},
         {140, 149, 0xD3, DEC_F_ADDR});
    ROWS(DECODE_CAN,
         T0 "can_frame,,123,48 69,2,0,0,0,0,ok,1A2B,ack\r\n"
         "3.00000e-02,can_frame,NO_ACK,1ABCDEF0,,0,1,1,0,0,ok,0012,nak\r\n"
         "5.00000e-02,can_frame,FRAMING|CUT,02A,48,9,0,0,1,1,not_checked,,\r\n",
         {100, 109, 0x123, DEC_F_ADDR | 2U << DEC_F_DLC_SHIFT}, {110, 119, 0x48, 0}, {120, 124, 0x69, 0},
         {125, 129, 0x1A2B, DEC_F_STOP | DEC_F_ACK}, {130, 139, 0x1ABCDEF0, DEC_F_ADDR | DEC_F_EXT | DEC_F_READ},
         {140, 149, 0x12, DEC_F_STOP}, {150, 159, 0x2A, DEC_F_ADDR | DEC_F_FD | DEC_F_BRS | 9U << DEC_F_DLC_SHIFT},
         {160, 169, 0x48, DEC_F_FRAMING});
    ROWS(DECODE_MODBUS,
         T0 "modbus_frame,CHECK_FAILED,07,84 02,failed,C322\r\n"
         "4.00000e-02,modbus_frame,CUT|GAP,01,03 00,not_checked,\r\n",
         {100, 109, 7, DEC_F_ADDR}, {110, 119, 0x84, DEC_F_CMD}, {120, 129, 2, 0}, {130, 139, 0xC322, DEC_F_STOP | DEC_F_PARITY},
         {140, 149, 1, DEC_F_ADDR}, {150, 159, 3, DEC_F_CMD}, {170, 179, 0, DEC_F_GAP});
    // 1-Wire: the ROM code's CRC is not the transaction's end
    ROWS(DECODE_ONEWIRE,
         T0 "onewire_transaction,,33,28 5A 44,presence,ok\r\n"
         "6.00000e-02,onewire_transaction,NO_ACK,,,no_presence,\r\n",
         {100, 109, 0, DEC_F_START | DEC_F_ACK}, {110, 119, 0x33, DEC_F_CMD}, {120, 129, 0x28, 0}, {130, 139, 0x5A, DEC_F_STOP},
         {140, 149, 0x44, 0}, {160, 169, 0, DEC_F_START});
    ROWS(DECODE_MDIO,
         T0 "mdio_frame,,0C,R,1234,01,ack\r\n"
         "2.00000e-02,mdio_frame,NO_ACK,0D,R,FFFF,02,no_response\r\n"
         "4.00000e-02,mdio_frame,,0C,W,8000,00,\r\n",
         {100, 109, 0x2010C, DEC_F_ADDR | DEC_F_READ}, {110, 119, 0x1234, DEC_F_STOP | DEC_F_ACK},
         {120, 129, 0x2020D, DEC_F_ADDR | DEC_F_READ}, {130, 139, 0xFFFF, DEC_F_STOP},
         {140, 149, 0x1000C, DEC_F_ADDR}, {150, 159, 0x8000, DEC_F_STOP | DEC_F_ACK});
    ROWS(DECODE_IR,
         T0 "ir_nec_frame,,04,04 FB 45 BA,\r\n"
         "2.00000e-02,ir_nec_repeat,,,,\r\n"
         "3.00000e-02,ir_rc5_frame,,05,05 35,1\r\n",
         {100, 109, IR_NEC, DEC_F_START}, {110, 119, 0xBA45FB04U, DEC_F_STOP}, {120, 129, IR_REPEAT, DEC_F_START},
         {130, 139, IR_RC5 | 1U << 8, DEC_F_START}, {140, 149, 0x0535, DEC_F_STOP | 2U << IR_KIND_SHIFT});
    ROWS(DECODE_WS2812,
         T0 "ws2812_led,,0001,FF 80 00\r\n"
         "1.00000e-02,ws2812_led,AMBIGUOUS,0002,00 00 10\r\n",
         {100, 109, 0x01FF8000, 0}, {110, 119, 0x02000010, DEC_F_PARITY});

    // The longest list of good LEDs fits the record buffer; rows that don't fit are left out whole
    static struct dec_item leds[DECODE_MAX];
    for (unsigned i = 0; i < DECODE_MAX; i++)
        leds[i] = (struct dec_item){(uint16_t)(101 + i), (uint16_t)(101 + i), (uint32_t)(i + 1) << 24 | 0xFFFFFFU, 0};
    const char *last = strstr(rows(DECODE_WS2812, leds, DECODE_MAX, DEEP_LEN), ",00C8,FF FF FF\r\n");
    CHECK(last && !last[16]);
    CHECK(!strcmp(rows(DECODE_WS2812, leds, 3, 120),
                  "1.00000e-03,ws2812_led,,0001,FF FF FF\r\n2.00000e-03,ws2812_led,,0002,FF FF FF\r\n"));
    if (!failures) printf("decode_csv: ok\n");
    return failures != 0;
}
