// Modbus RTU ("MODBUS over Serial Line" V1.02, 2.5.1): UART bytes grouped into frames by their silences (decode.h)
#include "decode.h"

uint16_t modbus_crc(uint16_t crc, uint8_t b) {
    crc ^= b;
    for (int i = 0; i < 8; i++) crc = crc & 1U ? (uint16_t)(crc >> 1 ^ 0xA001U) : (uint16_t)(crc >> 1);
    return crc;
}

void modbus_frames(struct dec_result *r, uint32_t n, float spb, const struct uart_fmt *f, uint32_t baud, float spus) {
    modbus_frames_meta(r,n,spb,f,baud,spus,0);
}

void modbus_frames_meta(struct dec_result *r, uint32_t n, float spb, const struct uart_fmt *f, uint32_t baud, float spus, uint8_t *detail) {
    float chr = spb * (float)(1 + f->bits + (f->parity != UART_PARITY_NONE) + f->stop);
    float t15 = baud > 19200 ? 750.0f * spus : 1.5f * chr, t35 = baud > 19200 ? 1750.0f * spus : 3.5f * chr;
    struct dec_item *it = r->item;
    unsigned in = 0, out = 0, total = r->n;
    float end = (float)(r->cut ? r->cut : n - 1);  // what follows the last byte listed: a refused one, or the record's end
    uint32_t prev_end = r->lost;  // the silence before the first byte: from the last one dropped, or the record's start
    while (in < total) {
        unsigned a = in, b = in + 1;  // a frame: items a .. b-1, each less than 3.5 characters after the last
        while (b < total && (float)(it[b].start - it[b - 1].end) < t35) b++;
        bool opened = (float)it[a].start - (float)prev_end >= t35;  // a fast sender's byte starts before PREV_END
        bool closed = b < total || end - (float)it[b - 1].end >= t35;
        prev_end = it[b - 1].end;
        in = b;
        if (!opened) continue;  // inside a frame begun before: not readable
        unsigned bytes = b - a, data_end = closed && bytes >= 4 ? b - 2 : b;
        uint16_t crc = 0xFFFF;
        for (unsigned i = a; i < data_end; i++) {
            struct dec_item x = it[i];
            crc = modbus_crc(crc, (uint8_t)x.value);
            if (i == a) x.flags |= DEC_F_ADDR;
            if (i == a + 1) x.flags |= DEC_F_CMD;
            if (i > a && (float)(x.start - it[i - 1].end) > t15) x.flags |= DEC_F_GAP;
            it[out++] = x;
        }
        if (data_end < b) {  // the CRC: low byte first
            struct dec_item lo = it[data_end], hi = it[data_end + 1];
            if (detail) {
                unsigned extra = (lo.flags | hi.flags) & DEC_F_PARITY ? MB_CRC_PARITY : 0;
                if ((float)(lo.start - it[data_end-1].end) > t15 || (float)(hi.start-lo.end) > t15) extra |= MB_CRC_GAP;
                detail[out] = (uint8_t)extra;
            }
            uint32_t got = lo.value | hi.value << 8;
            unsigned fl = DEC_F_STOP | ((lo.flags | hi.flags) & (DEC_F_FRAMING | DEC_F_PARITY)) |
                          (got != crc ? DEC_F_PARITY : 0U);
            it[out++] = (struct dec_item){lo.start, hi.end, got, (uint16_t)fl};
        } else if (closed && out) {
            it[out - 1].flags |= DEC_F_FRAMING;  // under four bytes: no frame
        }
    }
    r->n = (uint16_t)out;
}
