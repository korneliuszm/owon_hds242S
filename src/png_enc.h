// A PNG written row by row from 4-bit indexed pixels: our own small deflate encoder (fixed Huffman codes, matches of
// distance 1 and of one scanline only, a stored block for a row that would grow), no library code. 320x240, colour
// type 3 with a 16-entry PLTE, filter 0. Hardware-free: tests/test_png_enc.c writes images that tests/test_png_enc.py
// reads back with zlib and checks every chunk CRC and the Adler-32. docs/internals.md "Screenshots".
#ifndef PNG_ENC_H
#define PNG_ENC_H

#include <stddef.h>
#include <stdint.h>

#define PNG_W 320U
#define PNG_H 240U
#define PNG_ROW_BYTES (PNG_W / 2U)         // two pixels a byte, even column in the high nibble
#define PNG_ROWS_PER_PIECE 6U              // one IDAT chunk per piece: a read-back block is 6 rows
#define PNG_PIECE_MAX 1280U                // the largest piece (a first piece of 6 stored rows, signature to PLTE included)
// The whole file at its worst (every row a stored block of 166 bytes, plus up to a byte of alignment): 93 bytes of headers, 40 IDAT
// chunks of 12, the zlib header, trailer and IEND. Measured 40,431 on noise; a slot of 10 sectors holds 40,704 after its header page.
#define PNG_FILE_MAX 40600U

struct png_enc {
    const uint16_t *pal;  // 16 RGB565 colours
    uint32_t acc;         // deflate bits not yet a whole byte
    uint32_t adler_a, adler_b;
    uint16_t row;         // rows done
    uint8_t nacc;
    uint8_t cur[PNG_ROW_BYTES + 1U], prev[PNG_ROW_BYTES + 1U];  // scanlines with their filter byte
};

void png_init(struct png_enc *e, const uint16_t *pal16);
// Takes NROWS packed rows (PNG_ROW_BYTES each, back to back) and writes the next piece of the file at OUT (at most
// PNG_PIECE_MAX bytes): before the first row the signature, IHDR and PLTE, then one IDAT chunk, and after the last row
// the Adler-32 inside it and the IEND chunk. Returns the length.
size_t png_rows(struct png_enc *e, const uint8_t *rows, unsigned nrows, uint8_t *out);
int png_done(const struct png_enc *e);  // every row has been given

#endif
