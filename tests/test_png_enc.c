// png_enc.c: writes test images (flat, noise, worst case, UI-like, stripes, a real preview frame when given) as PNG files
// beside their raw pixels, checks the size bounds; tests/test_png_enc.py then reads every file back with zlib and checks
// the chunk CRCs, the Adler-32 and the pixels.
//   test_png_enc <out dir> [frame.raw ...]   (a frame file is 38,400 bytes of 4-bit pixels)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "png_enc.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static const uint16_t PAL[16] = {0x0000, 0xFFFF, 0x3A0C, 0x10A3, 0xFF20, 0x6E3E, 0x07E0, 0xCE9B,
                                 0xF8E0, 0x4A69, 0x2187, 0x7431, 0xFBE4, 0x17DE, 0xB9F7, 0x9CD3};

static uint8_t img[PNG_H * PNG_ROW_BYTES];
static uint8_t file[PNG_FILE_MAX + 4096];

static unsigned rnd_state = 12345;
static unsigned rnd(void) {
    rnd_state = rnd_state * 1103515245U + 12345U;
    return rnd_state >> 16;
}

static void px(unsigned x, unsigned y, unsigned c) {
    uint8_t *b = &img[y * PNG_ROW_BYTES + x / 2];
    *b = (x & 1U) ? (uint8_t)((*b & 0xF0) | c) : (uint8_t)((*b & 0x0F) | c << 4);
}

static void rect(unsigned x0, unsigned y0, unsigned w, unsigned h, unsigned c) {
    for (unsigned y = y0; y < y0 + h && y < PNG_H; y++) {
        for (unsigned x = x0; x < x0 + w && x < PNG_W; x++) px(x, y, c);
    }
}

// A scope-like screen: a bar, panels, "text" (a dense 5x7 dot pattern), a trace line
static void ui_like(void) {
    memset(img, 0x33, sizeof img);
    rect(0, 0, 320, 19, 3);
    rect(2, 2, 60, 15, 12);
    for (unsigned i = 0; i < 20; i++) {  // glyph-like blocks in the bar
        for (unsigned y = 0; y < 7; y++) {
            for (unsigned x = 0; x < 5; x++) {
                if (rnd() & 1U) px(70 + i * 6 + x, 6 + y, 8);
            }
        }
    }
    rect(10, 19, 302, 202, 0);
    for (unsigned x = 10; x < 312; x += 30) rect(x, 19, 1, 202, 10);  // grid
    for (unsigned y = 19; y < 221; y += 25) rect(10, y, 302, 1, 10);
    for (unsigned x = 10; x < 312; x++) px(x, 120 + (unsigned)(60.0 * (double)((x * 7U) % 40U) / 40.0) - 30U, 4);
    rect(0, 221, 320, 19, 3);
    for (unsigned i = 0; i < 40; i++) {
        for (unsigned y = 0; y < 7; y++) {
            for (unsigned x = 0; x < 5; x++) {
                if (rnd() & 1U) px(4 + i * 6 + x, 226 + y, 8);
            }
        }
    }
}

static unsigned encode(const char *dir, const char *name, size_t *file_len) {
    struct png_enc e;
    png_init(&e, PAL);
    size_t n = 0;
    unsigned pieces = 0, max_piece = 0;
    for (unsigned r = 0; r < PNG_H; r += PNG_ROWS_PER_PIECE) {
        size_t k = png_rows(&e, img + r * PNG_ROW_BYTES, PNG_ROWS_PER_PIECE, file + n);
        if (k > max_piece) max_piece = (unsigned)k;
        n += k;
        pieces++;
        CHECK(n <= sizeof file);
    }
    CHECK(png_done(&e) && pieces == 40);
    CHECK(max_piece <= PNG_PIECE_MAX);
    CHECK(n <= PNG_FILE_MAX);
    char path[512];
    snprintf(path, sizeof path, "%s/%s.png", dir, name);
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(file, 1, n, f);
        fclose(f);
    }
    snprintf(path, sizeof path, "%s/%s.raw", dir, name);
    f = fopen(path, "wb");
    if (f) {
        fwrite(img, 1, sizeof img, f);
        fclose(f);
    }
    *file_len = n;
    printf("  %-12s %6zu bytes, largest piece %u\n", name, n, max_piece);
    return max_piece;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("usage: test_png_enc <out dir> [frame.raw ...]\n");
        return 2;
    }
    const char *dir = argv[1];
    mkdir(dir, 0777);
    size_t n;

    memset(img, 0x00, sizeof img);
    encode(dir, "flat0", &n);
    CHECK(n < 2000);  // 240 rows of one copy each, plus 40 chunks' overhead
    memset(img, 0x77, sizeof img);
    encode(dir, "flat7", &n);
    CHECK(n < 2000);  // 240 rows of one copy each, plus 40 chunks' overhead
    memset(img, 0xFF, sizeof img);
    encode(dir, "flatF", &n);
    CHECK(n < 2000);  // 240 rows of one copy each, plus 40 chunks' overhead

    for (unsigned i = 0; i < sizeof img; i++) img[i] = (uint8_t)(rnd() & 0xFFU);
    encode(dir, "noise", &n);
    CHECK(n > 38000);
    // the worst case for fixed codes: every byte 0x90 or more (9 bits each), no repeats; stored rows keep it under bound
    for (unsigned i = 0; i < sizeof img; i++) img[i] = (uint8_t)(0x90U + (rnd() % 0x70U));
    encode(dir, "worst", &n);
    CHECK(n > 38700 && n <= PNG_FILE_MAX);
    // the same with the next row repeating the one above: copies win
    for (unsigned y = 1; y < PNG_H; y++) memcpy(&img[y * PNG_ROW_BYTES], img, PNG_ROW_BYTES);
    encode(dir, "repeat", &n);
    CHECK(n < 4000);

    for (unsigned y = 0; y < PNG_H; y++) {  // vertical stripes
        for (unsigned x = 0; x < PNG_W; x++) px(x, y, (x / 8U) & 15U);
    }
    encode(dir, "stripes", &n);
    CHECK(n < 3000);
    for (unsigned y = 0; y < PNG_H; y++) {  // a checkerboard
        for (unsigned x = 0; x < PNG_W; x++) px(x, y, (x + y) & 1U);
    }
    encode(dir, "checker", &n);
    for (unsigned y = 0; y < PNG_H; y++) {  // a gradient down the rows
        for (unsigned x = 0; x < PNG_W; x++) px(x, y, y / 15U);
    }
    encode(dir, "gradient", &n);
    CHECK(n < 3000);
    // rows of random kinds (noise, flat, the row above, runs): the bound holds whatever the bit alignment between blocks
    for (unsigned t = 0; t < 400; t++) {
        for (unsigned y = 0; y < PNG_H; y++) {
            uint8_t *r = &img[y * PNG_ROW_BYTES];
            switch (rnd() % 5U) {
            case 0: for (unsigned i = 0; i < PNG_ROW_BYTES; i++) r[i] = (uint8_t)rnd(); break;
            case 1: for (unsigned i = 0; i < PNG_ROW_BYTES; i++) r[i] = (uint8_t)(0x90U + rnd() % 0x70U); break;
            case 2: memset(r, (int)(rnd() & 0xFFU), PNG_ROW_BYTES); break;
            case 3: if (y) memcpy(r, r - PNG_ROW_BYTES, PNG_ROW_BYTES); break;
            default:
                for (unsigned i = 0; i < PNG_ROW_BYTES; i++) r[i] = (i % 7U) ? r[i ? i - 1 : 0] : (uint8_t)(0x90U + rnd() % 0x70U);
                break;
            }
        }
        if (t < 3) {
            char nm[16];
            snprintf(nm, sizeof nm, "mixed%u", t);
            encode(dir, nm, &n);
        } else {
            struct png_enc e;
            png_init(&e, PAL);
            size_t total = 0;
            for (unsigned r = 0; r < PNG_H; r += PNG_ROWS_PER_PIECE) total += png_rows(&e, img + r * PNG_ROW_BYTES, PNG_ROWS_PER_PIECE, file);
            CHECK(total <= PNG_FILE_MAX);
        }
    }
    ui_like();
    encode(dir, "ui", &n);
    CHECK(n < 12000);

    for (int a = 2; a < argc; a++) {  // frames from the UI preview: name from the file
        FILE *f = fopen(argv[a], "rb");
        if (!f || fread(img, 1, sizeof img, f) != sizeof img) {
            printf("FAIL cannot read %s\n", argv[a]);
            fails++;
            if (f) fclose(f);
            continue;
        }
        fclose(f);
        const char *base = strrchr(argv[a], '/');
        char name[128];
        snprintf(name, sizeof name, "frame-%s", base ? base + 1 : argv[a]);
        char *dot = strrchr(name, '.');
        if (dot) *dot = 0;
        encode(dir, name, &n);
    }
    printf("%s\n", fails ? "png_enc: FAILED" : "png_enc: OK");
    return fails != 0;
}
