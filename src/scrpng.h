// The composed screen (the MCU layer and the FPGA's grid and traces, read back through the FPGA as DISP:DATA? does)
// as a PNG, one 6-row block at a time: pixels are mapped to the 16 colours the screen can show (black, white, the UI
// palette C0-CC and CD, which the FPGA's own layer uses too) and given to png_enc.c. Hardware-free over struct
// scrpng_hw. It works in the first SCRPNG_BUF_USED bytes of the record buffer, which the caller owns meanwhile.
#ifndef SCRPNG_H
#define SCRPNG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "png_enc.h"

struct scrpng_hw {
    void (*begin)(void);                        // composed read-back on: no frame may be sent until end()
    bool (*trigger)(unsigned block);            // block 0-39 (6 rows, 1,920 pixels) ready to read; false: the FPGA did not answer
    void (*pixels)(uint16_t *px, unsigned n);   // the next N RGB565 pixels of that block
    void (*end)(void);
};

#define SCRPNG_SETTLE_MS 100U       // after begin(), as DISP:DATA? waits
#define SCRPNG_RESERVE_MAX 192U     // bytes a caller may keep in front of a piece: USB's rest is under 64, USART0's up to UART_REFILL_AT (56)
#define SCRPNG_BUF_USED 3200U       // of the buffer: piece at the start, scratch from 1,536
_Static_assert(SCRPNG_RESERVE_MAX + PNG_PIECE_MAX <= 1536U, "a piece and its reserve fit before the scratch");

enum scrpng_r { SCRPNG_IDLE, SCRPNG_WAIT, SCRPNG_PIECE, SCRPNG_LAST, SCRPNG_FAIL };

// The same read-back as a 4-bit BMP (DISP:DATA?, OpenOSC's form): 118 bytes of header and palette, then the rows top-down
#define SCRBMP_HEADER 118U
#define SCRBMP_BYTES (SCRBMP_HEADER + PNG_W * PNG_H / 2U)  // 38,518

// Starts a read-back into BUF (at least SCRPNG_BUF_USED bytes). PAL13 are regs C0-CC, PAL_CD reg CD (RGB565).
void scrpng_start(const struct scrpng_hw *hw, uint8_t *buf, const uint16_t *pal13, uint16_t pal_cd, uint32_t now_ms);
void scrpng_start_bmp(const struct scrpng_hw *hw, uint8_t *buf, const uint16_t *pal13, uint16_t pal_cd, uint32_t now_ms);
// One step (about one block: 1,920 reads and 6 encoded rows). WAIT: not ready yet. PIECE/LAST: the next bytes of the file are
// at *PIECE, N long, placed RESERVE bytes into the buffer; LAST ends the read-back (end() called). The piece stays valid
// until the next step.
enum scrpng_r scrpng_step(uint32_t now_ms, size_t reserve, uint8_t **piece, size_t *n);
void scrpng_stop(void);   // ends a read-back early (end() called)
bool scrpng_active(void); // begun and not yet ended: the frame must not be sent
uint32_t scrpng_inexact(void);   // pixels that matched none of the 16 colours (given the nearest)
uint32_t scrpng_timeouts(void);  // blocks the FPGA did not answer (read as black)

#endif
