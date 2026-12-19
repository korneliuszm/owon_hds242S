// The composite device's descriptors (usb_desc.c): lengths, interface and endpoint numbering, the interface association,
// the CDC functional descriptors, the BOS and MS OS 2.0 chain, and that every endpoint fits the packet memory.
#include <stdio.h>
#include <string.h>

#include "usb_desc.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static unsigned u16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }

struct ep {
    unsigned addr, attr, mps;
};

int main(void) {
    const uint8_t *d = usbd_device_desc;
    CHECK(d[0] == 18 && d[1] == 1 && d[4] == 0xEF && d[5] == 2 && d[6] == 1);  // miscellaneous, IAD
    CHECK(d[7] == USBD_MPS0 && u16(d + 2) >= 0x0201 && d[17] == 1);

    const uint8_t *c = usbd_config_desc;
    CHECK(c[0] == 9 && c[1] == 2 && u16(c + 2) == sizeof usbd_config_desc && c[4] == USBD_IF_COUNT && c[5] == 1);
    struct ep eps[8];
    unsigned nep = 0, nif = 0, iad_first = 99, iad_count = 0, cur_if = 99, in_if[8] = {0};
    unsigned union_master = 99, union_slave = 99, call_data = 99;
    unsigned cls[4] = {0}, sub[4] = {0}, proto[4] = {0}, ifeps[4] = {0};
    for (size_t o = c[0]; o < sizeof usbd_config_desc;) {
        const uint8_t *p = c + o;
        CHECK(p[0] >= 2 && o + p[0] <= sizeof usbd_config_desc);
        if (p[1] == 4) {  // interface
            CHECK(p[2] == nif && p[3] == 0);
            cur_if = p[2];
            cls[nif] = p[5];
            sub[nif] = p[6];
            proto[nif] = p[7];
            ifeps[nif] = p[4];
            nif++;
        } else if (p[1] == 5) {
            CHECK(nep < 8 && p[0] == 7);
            eps[nep] = (struct ep){p[2], p[3], u16(p + 4)};
            in_if[nep] = cur_if;
            nep++;
        } else if (p[1] == 11) {
            iad_first = p[2];
            iad_count = p[3];
        } else if (p[1] == 0x24 && p[2] == 0x06) {
            union_master = p[3];
            union_slave = p[4];
        } else if (p[1] == 0x24 && p[2] == 0x01) {
            call_data = p[4];
        }
        o += p[0];
    }
    CHECK(nif == USBD_IF_COUNT && nep == 7);
    // the vendor interface first, class 0xFF, endpoints 0x81 and 0x01 of 64 bytes, as the loader's
    CHECK(cls[0] == 0xFF && ifeps[0] == 2 && eps[0].addr == 0x81 && eps[0].mps == 64 && eps[1].addr == 0x01 && eps[1].mps == 64);
    CHECK(cls[1] == 8 && sub[1] == 6 && proto[1] == 0x50);
    CHECK(cls[2] == 2 && sub[2] == 2 && proto[2] == 0 && cls[3] == 0x0A);
    CHECK(iad_first == USBD_IF_CDC_COMM && iad_count == 2);
    CHECK(union_master == USBD_IF_CDC_COMM && union_slave == USBD_IF_CDC_DATA && call_data == USBD_IF_CDC_DATA);
    // every endpoint once, number and direction; bulk or interrupt; packet sizes legal for full speed
    unsigned in_total = 0;
    for (unsigned i = 0; i < nep; i++) {
        for (unsigned j = i + 1; j < nep; j++) CHECK(eps[i].addr != eps[j].addr);
        CHECK((eps[i].addr & 0x0F) >= 1 && (eps[i].addr & 0x0F) < USBD_EP_COUNT);
        CHECK(eps[i].attr == 2 || (eps[i].attr == 3 && eps[i].addr == (0x80U | USBD_EP_NOTIFY)));
        CHECK(eps[i].mps == 8 || eps[i].mps == 16 || eps[i].mps == 32 || eps[i].mps == 64);
        in_total += eps[i].mps;
    }
    // the packet memory: buffers of the descriptors plus both control buffers and the table
    CHECK(in_total + 2 * USBD_MPS0 + PMA_BT_END == PMA_END);
    CHECK(PMA_END <= PMA_SIZE);
    CHECK(in_if[2] == USBD_IF_MSC && in_if[3] == USBD_IF_MSC && in_if[4] == USBD_IF_CDC_COMM && in_if[5] == USBD_IF_CDC_DATA);
    // bulk OUT max packet holds a CBW (31 bytes)
    CHECK(USBD_MPS_MSC_OUT >= 31);

    const uint8_t *b = usbd_bos_desc;
    CHECK(b[0] == 5 && b[1] == 0x0F && u16(b + 2) == sizeof usbd_bos_desc && b[4] == 1);
    CHECK(b[5] == 28 && b[6] == 0x10 && b[7] == 5 && 5 + b[5] == sizeof usbd_bos_desc);
    static const uint8_t uuid[16] = {0xDF, 0x60, 0xDD, 0xD8, 0x89, 0x45, 0xC7, 0x4C, 0x9C, 0xD2, 0x65, 0x9D, 0x9E, 0x64, 0x8A, 0x9F};
    CHECK(memcmp(b + 9, uuid, 16) == 0);
    CHECK(u16(b + 29) == sizeof usbd_msos_desc && b[31] == USBD_MS_VENDOR_CODE);

    // MS OS 2.0 set: header, configuration subset, function subset, compatible ID, registry property, totals nesting
    const uint8_t *m = usbd_msos_desc;
    CHECK(u16(m) == 10 && u16(m + 2) == 0 && u16(m + 8) == sizeof usbd_msos_desc);
    CHECK(u16(m + 10) == 8 && u16(m + 12) == 1 && u16(m + 16) == sizeof usbd_msos_desc - 10);
    CHECK(u16(m + 18) == 8 && u16(m + 20) == 2 && m[22] == USBD_IF_VENDOR && u16(m + 24) == sizeof usbd_msos_desc - 18);
    CHECK(u16(m + 26) == 20 && u16(m + 28) == 3 && memcmp(m + 30, "WINUSB\0\0", 8) == 0);
    CHECK(u16(m + 46) == 132 && u16(m + 48) == 4 && u16(m + 50) == 7 && u16(m + 52) == 42);
    CHECK(46 + 132 == sizeof usbd_msos_desc);
    CHECK(u16(m + 54 + 42) == 80);  // the GUID: 38 characters, a terminator and the list's
    CHECK(m[98] == '{' && m[98 + 2 * 37] == '}' && 98 + 80 == sizeof usbd_msos_desc);

    printf(fails ? "test_usb_desc: %d failures\n" : "test_usb_desc: all passed\n", fails);
    return fails ? 1 : 0;
}
