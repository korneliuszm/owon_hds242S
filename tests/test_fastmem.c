// src/fastmem.c (built as os_memset) against the host's memset: every start alignment, every length to 150, edge
// bytes around the block untouched, the value truncated to a byte, and the return value.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

void *os_memset(void *dst, int c, size_t n);

static int failures;
#define CHECK(c) do { if (!(c)) { failures++; printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

int main(void) {
    static uint8_t a[256], b[256];
    const int values[] = {0x00, 0xA5, 0xFF, 0x3B, 0x1FF, -1, 0x1234};
    for (unsigned vi = 0; vi < sizeof values / sizeof values[0]; vi++) {
        for (size_t off = 0; off < 8; off++) {
            for (size_t n = 0; n <= 150; n++) {
                for (size_t i = 0; i < sizeof a; i++) a[i] = b[i] = (uint8_t)(i * 7 + 1);
                void *r = os_memset(a + 16 + off, values[vi], n);
                memset(b + 16 + off, values[vi], n);
                CHECK(r == a + 16 + off);
                CHECK(memcmp(a, b, sizeof a) == 0);
            }
        }
    }
    static uint8_t big[38400 + 8];  // the frame
    os_memset(big + 4, 0x33, 38400);
    CHECK(big[3] == 0 && big[4] == 0x33 && big[4 + 38399] == 0x33 && big[4 + 38400] == 0);
    printf(failures ? "test_fastmem: %d FAILED\n" : "test_fastmem: ok\n", failures);
    return failures != 0;
}
