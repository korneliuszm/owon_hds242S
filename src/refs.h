// Reference waveforms R1-R4 in the SPI data flash: the scope's screen readout of one channel (300 columns, a (max, min)
// pair each, counts above the screen's centre with the position included) and what it was taken at. Hardware-free over
// dataflash.h (tests/test_refs.c on the fake chip); docs/internals.md "Reference waveforms".
//
// Each reference has two sectors used in turn: a save programs the spare one (data first, its header last, so a save cut
// short leaves the old reference), and the old one becomes the spare. A spare is erased ahead, polled, never waited for.
// Nothing is kept in RAM but the headers: the screen reads a shown reference back from the flash at every redraw.
#ifndef REFS_H
#define REFS_H

#include <stdbool.h>
#include <stdint.h>

#define REF_SLOTS 4U
#define REF_POINTS 600U  // the screen readout as scope_read_screen gives it

struct ref_info {
    uint32_t seq;      // 1, 2, ... across the four
    uint8_t ch;        // 1 or 2
    uint8_t range;     // scope.h: 0 = 10 mV ... 9 = 10 V per division at the BNC
    uint8_t probe;     // index of 1X, 10X, 100X, 1000X
    uint8_t timebase;  // timebase.c's index: a fine one's nearest
    int16_t pos;       // counts, 25 per division
    int32_t hoff;      // horizontal position, columns
    uint16_t tb_fine;  // a fine timebase (timebase.h), else 0; header bytes 24-25, which older builds write as 0
    uint16_t v_fine;   // a fine V/div it was taken at (vdiv_code), else 0; bytes 26-27 the same way. The points are
                       // `range`'s counts all the same
};

enum ref_result { REF_OK, REF_NO_CHIP, REF_BUSY, REF_FAILED };

void refs_init(void);  // after df_open: reads and checks the 8 sectors (about 5 ms); without a ready chip all refuse
bool refs_valid(unsigned n);                          // n 0-3: holds a trace
bool refs_info(unsigned n, struct ref_info *i);       // false when empty
// Stores PTS (REF_POINTS) with I (its seq is assigned) in reference N. REF_BUSY while its spare sector is not erased yet
// or an erase runs on the chip: about 2 ms of page programs otherwise.
enum ref_result refs_save(unsigned n, const struct ref_info *i, const int8_t *pts);
enum ref_result refs_clear(unsigned n);               // empty: OK at once; else as a save
// Points OFF.. of reference N; false when it is empty or an erase runs on the chip (the read would wait for it)
bool refs_read(unsigned n, unsigned off, int8_t *buf, unsigned len);
bool refs_active(void);           // a spare sector is still to be checked or erased: settings writes wait
void refs_poll(bool may_erase);   // every main-loop pass: one small step (a blank check, or an erase started or seen done)
uint32_t refs_signature(void);    // changes with every save or clear

#endif
