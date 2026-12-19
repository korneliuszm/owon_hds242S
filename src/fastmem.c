// memset for the main image. newlib-nano's is a byte loop (4 instructions a byte): clearing the 38.4 KB frame and
// filling the waveform area took about 4 ms of a 6.6 ms redraw. This one stores words.
#include <stddef.h>
#include <stdint.h>

#ifndef FASTMEM_MEMSET
#define FASTMEM_MEMSET memset  // the host test builds it under another name
#endif

typedef uint32_t __attribute__((may_alias)) word_t;
typedef uint16_t __attribute__((may_alias)) half_t;

// Built with -fno-tree-loop-distribute-patterns (CMakeLists.txt): GCC would turn the loops below back into memset
void *FASTMEM_MEMSET(void *dst, int c, size_t n) {
    uint8_t *d = dst;
    uint8_t b = (uint8_t)c;
    if (n < 8) {
        while (n--) *d++ = b;
        return dst;
    }
    uint32_t w = b * 0x01010101U;
    if ((uintptr_t)d & 1U) {  // to a word boundary
        *d++ = b;
        n--;
    }
    if ((uintptr_t)d & 2U) {
        *(half_t *)d = (half_t)w;
        d += 2;
        n -= 2;
    }
    word_t *p = (word_t *)d;
    for (; n >= 32; n -= 32, p += 8) {
        p[0] = p[1] = p[2] = p[3] = p[4] = p[5] = p[6] = p[7] = w;
    }
    if (n & 16U) {
        p[0] = p[1] = p[2] = p[3] = w;
        p += 4;
    }
    if (n & 8U) {
        p[0] = p[1] = w;
        p += 2;
    }
    if (n & 4U) *p++ = w;
    d = (uint8_t *)p;
    if (n & 2U) {
        *(half_t *)d = (half_t)w;
        d += 2;
    }
    if (n & 1U) *d = b;
    return dst;
}
