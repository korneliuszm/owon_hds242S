// The decoded items (decode.h) as OpenOSC's event rows, which its panel reads (decode_csv.h). Its names for kinds,
// columns and flags (its csv_stream.cpp); only the columns a protocol fills are there, as clients take them by name.
#include "decode_csv.h"

#define RUN_MAX 16U  // UART and SPI: bytes in a row

static void text(scpi_out_t *o, const char *s) { scpi_out_str(o, s); }
static void ch(scpi_out_t *o, char c) { scpi_out_bytes(o, &c, 1); }
static void hex(scpi_out_t *o, uint32_t v, unsigned digits) {
    while (digits < 8 && v >> 4 * digits) digits++;
    while (digits--) ch(o, "0123456789ABCDEF"[v >> 4 * digits & 15]);
}

static bool runs(enum decode_proto p) { return decode_is_uart(p) || p == DECODE_SPI; }

static unsigned lead(enum decode_proto p) {  // the flag of a frame's first item
    return p == DECODE_I2C || p == DECODE_ONEWIRE || p == DECODE_IR ? DEC_F_START : DEC_F_ADDR;
}

// The row that starts at item I: its end (exclusive)
static unsigned row_end(const struct dec_item *it, unsigned n, unsigned i, enum decode_proto p) {
    unsigned j = i + 1;
    if (p == DECODE_WS2812) return j;
    if (runs(p)) {  // bytes without an error, under a byte's time apart
        int len = it[i].end - it[i].start;
        while (j < n && j - i < RUN_MAX && !it[j - 1].flags && !it[j].flags && it[j].start - it[j - 1].end <= len) j++;
        return j;
    }
    // 1-Wire's STOP is the ROM code's CRC: its transaction goes on
    while (j < n && !(it[j].flags & lead(p)) && (p == DECODE_ONEWIRE || !(it[j - 1].flags & DEC_F_STOP))) j++;
    return j;
}

unsigned decode_csv_rows(const struct dec_item *it, unsigned n, enum decode_proto p) {
    unsigned rows = 0;
    for (unsigned i = 0; i < n; i = row_end(it, n, i, p)) rows++;
    return rows;
}

// What a row says beside its bytes
enum { F_FRAMING = 1, F_PARITY = 2, F_CHECK = 4, F_NO_ACK = 8, F_CUT = 16, F_GAP = 32, F_AMBIGUOUS = 64 };

static unsigned row_flags(const struct dec_item *it, unsigned n, enum decode_proto p) {
    unsigned r = 0, first = it[0].flags, last = it[n - 1].flags;
    bool read = first & DEC_F_READ;
    for (unsigned i = 0; i < n; i++) {
        unsigned f = it[i].flags;
        if (f & DEC_F_FRAMING) r |= p == DECODE_I2C || p == DECODE_SPI ? F_CUT : F_FRAMING;
        if (f & DEC_F_PARITY)
            r |= p == DECODE_WS2812 ? F_AMBIGUOUS
                 : decode_is_uart(p) || ((p == DECODE_LIN || p == DECODE_MODBUS) && !(f & DEC_F_STOP)) ? F_PARITY : F_CHECK;
        if (p == DECODE_MODBUS && f & DEC_F_GAP) r |= F_GAP;
        if (p == DECODE_I2C && !(f & (DEC_F_ACK | DEC_F_FRAMING)) && (f & DEC_F_ADDR || !read)) r |= F_NO_ACK;
    }
    if (p == DECODE_ONEWIRE && first & DEC_F_START && !(first & DEC_F_ACK)) r |= F_NO_ACK;
    if (p == DECODE_MDIO && read && last & DEC_F_STOP && !(last & DEC_F_ACK)) r |= F_NO_ACK;
    if (p == DECODE_CAN && last & DEC_F_STOP && !(last & (DEC_F_ACK | DEC_F_FRAMING))) r |= F_NO_ACK;
    if (p == DECODE_LIN && first & DEC_F_ADDR && n == 1) r |= F_NO_ACK;  // no response
    else if ((p == DECODE_LIN || p == DECODE_CAN || p == DECODE_MODBUS) && !(last & DEC_F_STOP)) r |= F_CUT;
    return r;
}

static void flag_names(scpi_out_t *o, unsigned f) {
    static const char names[][13] = {"FRAMING", "PARITY", "CHECK_FAILED", "NO_ACK", "CUT", "GAP", "AMBIGUOUS"};
    bool sep = false;
    for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (!(f >> i & 1U)) continue;
        if (sep) ch(o, '|');
        text(o, names[i]);
        sep = true;
    }
}

static const char *kind(const struct dec_item *it, enum decode_proto p) {
    static const char kinds[][20] = {"", "uart_data", "i2c_transaction", "spi_frame", "uart_data", "uart_data", "lin_frame",
                                     "can_frame", "modbus_frame", "onewire_transaction", "mdio_frame", "", "ws2812_led"};
    static const char rest[][17] = {"i2c_fragment", "lin_fragment", "can_fragment", "modbus_fragment", "onewire_fragment",
                                    "mdio_fragment", "ir_fragment"};
    static const char ir[][14] = {"ir_nec_frame", "ir_nec_repeat", "ir_rc5_frame", "ir_rc6_frame"};
    if (runs(p) || p == DECODE_WS2812 || it->flags & lead(p)) return p == DECODE_IR ? ir[it->value & 3U] : kinds[p];
    return rest[p == DECODE_I2C ? 0 : p == DECODE_IR ? 6 : p - DECODE_LIN + 1];
}

// The data bytes of one item, a space between
static void data_bytes(scpi_out_t *o, uint32_t v, unsigned bytes, bool *sep) {
    while (bytes--) {
        if (*sep) ch(o, ' ');
        hex(o, v >> 8 * bytes & 0xFFU, 2);
        *sep = true;
    }
}

static void ascii(scpi_out_t *o, const struct dec_item *it, unsigned n) {
    ch(o, '"');
    for (unsigned i = 0; i < n; i++) {
        uint8_t c = (uint8_t)it[i].value;
        if (c == '\\') text(o, "\\\\");
        else if (c == '"') text(o, "\"\"");
        else if (c >= 32 && c < 127) ch(o, (char)c);
        else text(o, "\\x"), hex(o, c, 2);
    }
    ch(o, '"');
}

static void ir_cells(scpi_out_t *o, const struct dec_item *it, unsigned n) {  // id_hex,data_hex,toggle
    bool sep = false;
    unsigned k = it[0].value & 15U;
    if (n < 2 || !(it[0].flags & DEC_F_START)) {
        text(o, ",,");
        return;
    }
    uint32_t v = it[1].value;
    unsigned f = it[1].flags, bytes = (f >> IR_BYTES_SHIFT & 3U) + 1U, how = f >> IR_KIND_SHIFT & 3U;
    if (how == IR_NEC) {  // four bytes, the first received lowest
        hex(o, f & DEC_F_EXT ? v & 0xFFFFU : v & 0xFFU, f & DEC_F_EXT ? 4 : 2);
        ch(o, ',');
        for (unsigned i = 0; i < 4; i++) data_bytes(o, v >> 8 * i & 0xFFU, 1, &sep);
    } else if (how == IR_REPEAT || (how == IR_RC6 && f & DEC_F_EXT)) {  // bytes as received
        ch(o, ',');
        data_bytes(o, v >> (32U - 8U * bytes), bytes, &sep);
    } else {
        hex(o, v >> 8 & 0xFFU, 2);
        ch(o, ',');
        data_bytes(o, v & 0xFFFFU, 2, &sep);
    }
    ch(o, ',');
    if (k == IR_RC5 || k == IR_RC6) ch(o, it[0].value >> 8 & 1U ? '1' : '0');
}

static const char *crc_state(const struct dec_item *stop) {
    return !stop ? "not_checked" : stop->flags & DEC_F_PARITY ? "failed" : "ok";
}

static const char *ack(const struct dec_item *it, unsigned n, unsigned rf, enum decode_proto p) {
    const struct dec_item *last = &it[n - 1];
    if (p == DECODE_I2C) {
        if (!(it->flags & DEC_F_ADDR) || it->flags & DEC_F_FRAMING) return "";
        if (!(it->flags & DEC_F_ACK)) return "addr_nak";
        if (rf & F_NO_ACK) return "data_nak";
        return n > 1 && !(last->flags & (DEC_F_ACK | DEC_F_FRAMING)) ? "read_end_nak" : "ack";
    }
    if (p == DECODE_ONEWIRE) return !(it->flags & DEC_F_START) ? "" : rf & F_NO_ACK ? "no_presence" : "presence";
    if (p == DECODE_LIN) return rf & F_NO_ACK ? "no_response" : "";
    if (rf & F_NO_ACK) return p == DECODE_CAN ? "nak" : "no_response";
    return last->flags & DEC_F_ACK && (p == DECODE_CAN || it->flags & DEC_F_READ) ? "ack" : "";
}

// Everything after the flags
static void cells(scpi_out_t *o, const struct dec_item *it, unsigned n, unsigned rf, enum decode_proto p) {
    const struct dec_item *id = NULL, *stop = NULL;
    bool sep = false;
    if (p == DECODE_IR) {
        ir_cells(o, it, n);
        return;
    }
    if (runs(p)) {
        for (unsigned i = 0; i < n; i++) data_bytes(o, it[i].value, 1, &sep);
        if (p == DECODE_SPI) return;
        ch(o, ',');
        ascii(o, it, n);
        return;
    }
    if (p == DECODE_WS2812) {
        hex(o, it->value >> 24, 4);
        ch(o, ',');
        data_bytes(o, it->value, 3, &sep);
        return;
    }
    for (unsigned i = 0; i < n; i++) {
        if (it[i].flags & (p == DECODE_ONEWIRE ? DEC_F_CMD : DEC_F_ADDR) && !id) id = &it[i];
        if (it[i].flags & DEC_F_STOP && !stop) stop = &it[i];
    }
    if (id) {
        uint32_t v = id->value;
        if (p == DECODE_CAN) hex(o, v, id->flags & DEC_F_EXT ? 8 : 3);
        else hex(o, p == DECODE_I2C ? v >> 1 : p == DECODE_LIN ? v & 0x3FU : p == DECODE_MDIO ? v & 31U : v, 2);
    }
    ch(o, ',');
    if (p == DECODE_I2C || p == DECODE_MDIO) {
        if (id && !(p == DECODE_MDIO && id->flags & DEC_F_EXT)) ch(o, id->flags & DEC_F_READ ? 'R' : 'W');
        ch(o, ',');
    }
    for (unsigned i = 0; i < n; i++) {
        const struct dec_item *d = &it[i];
        if (d == id || (p == DECODE_ONEWIRE && d->flags & DEC_F_START)) continue;
        if (p == DECODE_MDIO) hex(o, d->value, 4);
        else if (d != stop || p == DECODE_I2C || p == DECODE_ONEWIRE) data_bytes(o, d->value, 1, &sep);
    }
    ch(o, ',');
    if (p == DECODE_CAN && id) {
        unsigned f = id->flags;
        scpi_out_int(o, f >> DEC_F_DLC_SHIFT);
        text(o, f & DEC_F_EXT ? ",1" : ",0");
        text(o, f & DEC_F_READ ? ",1" : ",0");
        text(o, f & DEC_F_FD ? ",1" : ",0");
        text(o, f & DEC_F_BRS ? ",1," : ",0,");
    } else if (p == DECODE_CAN) {
        text(o, ",,,,,");
    }
    if (p == DECODE_MDIO) {
        if (id) hex(o, id->value >> 8 & 31U, 2);
        ch(o, ',');
    }
    if (p == DECODE_CAN || p == DECODE_LIN || p == DECODE_MODBUS) {
        text(o, crc_state(stop));
        ch(o, ',');
        if (stop) hex(o, stop->value, p == DECODE_LIN ? 2 : 4);
        if (p == DECODE_MODBUS) return;
        ch(o, ',');
    }
    text(o, ack(it, n, rf, p));
    if (p == DECODE_ONEWIRE) {
        ch(o, ',');
        if (stop) text(o, crc_state(stop));
    }
    if (p == DECODE_I2C) text(o, it[n - 1].flags & DEC_F_STOP ? ",P" : ",");
}

static const char *header(enum decode_proto p) {
    switch (p) {
    case DECODE_SPI: return "data_hex";
    case DECODE_WS2812: return "id_hex,data_hex";
    case DECODE_I2C: return "id_hex,rw,data_hex,ack,end_cond";
    case DECODE_LIN: return "id_hex,data_hex,crc_state,crc_received,ack";
    case DECODE_CAN: return "id_hex,data_hex,can_dlc,can_extended,can_rtr,can_fd,can_brs,crc_state,crc_received,ack";
    case DECODE_MODBUS: return "id_hex,data_hex,crc_state,crc_received";
    case DECODE_ONEWIRE: return "id_hex,data_hex,ack,crc_state";
    case DECODE_MDIO: return "id_hex,rw,data_hex,reg_hex,ack";
    case DECODE_IR: return "id_hex,data_hex,toggle";
    default: return "data_hex,data_ascii";
    }
}

void decode_csv(scpi_out_t *o, const struct dec_item *it, unsigned n, enum decode_proto p, double rate_hz, int32_t trig) {
    text(o, "start_s,kind,flags,");
    text(o, header(p));
    text(o, "\r\n");
    for (unsigned i = 0, j; i < n; i = j) {
        size_t whole = o->len;
        j = row_end(it, n, i, p);
        unsigned rf = row_flags(&it[i], j - i, p);
        scpi_out_sci(o, (double)(it[i].start - trig) / rate_hz, 5);
        ch(o, ',');
        text(o, kind(&it[i], p));
        ch(o, ',');
        flag_names(o, rf);
        ch(o, ',');
        cells(o, &it[i], j - i, rf, p);
        text(o, "\r\n");
        if (o->overflow) {
            o->len = whole;
            o->overflow = false;
            return;
        }
    }
}
