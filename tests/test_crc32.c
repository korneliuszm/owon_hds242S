// crc32.c against zlib's values: the loader refuses any image whose CRC differs from what the host sent.
#include <stdio.h>
#include <string.h>

#include "crc32.h"

static int fails;
#define CHECK(c)                                              \
    do {                                                      \
        if (!(c)) {                                           \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                          \
        }                                                     \
    } while (0)

int main(void) {
    CHECK(crc32(0, "", 0) == 0x00000000U);
    CHECK(crc32(0, "123456789", 9) == 0xCBF43926U);  // the standard check value
    CHECK(crc32(0, "The quick brown fox jumps over the lazy dog", 43) == 0x414FA339U);
    CHECK(crc32(crc32(0, "12345", 5), "6789", 4) == 0xCBF43926U);  // chains as zlib's
    static unsigned char ff[2048];
    memset(ff, 0xFF, sizeof ff);
    CHECK(crc32(0, ff, sizeof ff) == 0x3F55D17FU);  // python3 -c "import zlib; print(hex(zlib.crc32(b'\xff'*2048)))"
    printf("%s\n", fails ? "crc32: FAILED" : "crc32: OK");
    return fails != 0;
}
