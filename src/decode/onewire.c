// 1-Wire at standard speed (Maxim AN126 / DS18B20 timing, as OpenOSC's onewire.cpp): resets, presence, slots (decode.h)
#include "decode.h"

uint8_t onewire_crc(uint8_t crc, uint8_t b) {
    for (int i = 0; i < 8; i++) {
        bool mix = (crc ^ b) & 1U;
        crc >>= 1;
        b >>= 1;
        if (mix) crc ^= 0x8C;  // X8 + X5 + X4 + 1, reflected
    }
    return crc;
}

int onewire_decode(const struct dig *d, float spus, struct dec_result *r) {
    dec_reset(r);
    if (15.0f * spus < ONEWIRE_MIN_SAMPLES) return -1;
    float reset_min = 480.0f * spus - 1.0f, answer = 300.0f * spus + 1.0f, one_max = 15.0f * spus + 1.0f,
          zero_max = 120.0f * spus + 1.0f, slot_min = 60.0f * spus - 1.0f;
    bool open = false, presence_window = false, cmd_seen = false, rom = false;
    unsigned bits = 0, rom_bytes = 0, bf = 0;  // bf: the byte's slots' flags
    int reset_item = -1;  // the last reset's item; -1 when the array was full
    uint8_t shift = 0, crc = 0;
    uint32_t reset_end = 0, byte_first = 0, last_slot = 0, last_end = 0;
    uint32_t fall = dig_at(d, 0) ? dig_find(d, 0, 0) : 0;
    while (fall < d->n) {
        uint32_t rise = dig_find(d, fall, 1);
        if (rise >= d->n) break;  // low at the record's end: not judged
        float low = (float)(rise - fall);
        if (low >= reset_min) {  // a reset: its item, then the devices' presence pulse in the next 300 us
            reset_item = r->n < r->cap ? (int)r->n : -1;
            dec_push(r, fall, rise - 1, 0, DEC_F_START);
            open = presence_window = true;
            cmd_seen = rom = false;
            bits = rom_bytes = bf = 0;
            shift = crc = 0;
            reset_end = rise;
        } else if (open && presence_window && (float)(fall - reset_end) <= answer) {
            if (reset_item >= 0) r->item[reset_item].flags |= DEC_F_ACK;
            last_end = rise;
        } else if (open) {
            presence_window = false;
            if (low > zero_max) bf |= DEC_F_FRAMING;  // longer than a 0, shorter than a reset
            if (bits == 0) byte_first = fall;
            else if ((float)(fall - last_slot) < slot_min) bf |= DEC_F_FRAMING;  // slots closer than 60 us
            last_slot = fall;
            if (low <= one_max) shift = (uint8_t)(shift | 1U << bits);
            last_end = (float)(rise - fall) > slot_min ? rise : fall + (uint32_t)slot_min;
            if (++bits == 8) {
                unsigned g = bf;
                if (!cmd_seen) {
                    cmd_seen = true;
                    rom = shift == 0x33 || shift == 0x55;  // Read ROM, Match ROM: a ROM code follows
                    g |= DEC_F_CMD;
                } else if (rom && rom_bytes < 8) {
                    if (++rom_bytes < 8) crc = onewire_crc(crc, shift);
                    else g |= DEC_F_STOP | (shift != crc ? DEC_F_PARITY : 0U);  // the ROM code's CRC
                }
                uint32_t end = last_end < d->n ? last_end - 1U : d->n - 1U;
                dec_push(r, byte_first, end, shift, g);
                bits = bf = 0;
                shift = 0;
            }
        }
        fall = dig_find(d, rise, 0);
    }
    return r->n;
}
