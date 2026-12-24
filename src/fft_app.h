// The scope's FFT view: reads the stopped or running record of one channel now and then, transforms it (fft.c) and keeps
// the spectrum as 300 plot columns, the peak and a cursor. HDS242S V12 only: the work area lives in RAM above the 64 KB
// the image is linked into (ld/app.ld.in).
#ifndef FFT_APP_H
#define FFT_APP_H

#include <stdbool.h>
#include <stdint.h>

#define FFT_COLS 300U
#define FFT_PLOT_H 175U  // plot rows: 7 divisions of 25, 10 dB each

enum fft_field {
    FFT_F_SHOW, FFT_F_SOURCE, FFT_F_WINDOW, FFT_F_POINTS, FFT_F_UNIT, FFT_F_REF, FFT_F_RANGE, FFT_F_MARKER, FFT_FIELDS
};
// SHOW 0/1; SOURCE 0 CH1, 1 CH2; WINDOW fft.h's order; POINTS 0-2 for 1024, 2048, 4096; UNIT 0 dB, 1 linear;
// REF (dB view) 0 auto, 1-9: +40 .. -40 dBV at the top; RANGE (linear view) 0 auto, 1-13: 10 V .. 1 mV rms at the top;
// MARKER 0 the peak, 1 the cursor the arrows move
int fft_app_get(enum fft_field f);
void fft_app_set(enum fft_field f, int v);  // out of range: ignored

enum fft_state { FFT_NONE, FFT_OK, FFT_SLOW, FFT_CH_OFF, FFT_FAILED, FFT_BUSY };

struct fft_info {
    enum fft_state state;
    uint8_t ch, win;
    uint16_t n;                  // points of the last transform
    bool db;
    float rate_hz;               // the record's sample rate
    const uint8_t *h;            // FFT_COLS column heights, 0 .. FFT_PLOT_H
    uint16_t cur;                // the marker's column
    bool manual;
    float cur_hz, cur_db, cur_v;  // at the marker (Vrms, dBV rms)
    bool peak_ok;
    float peak_hz, peak_db, peak_v;
    float top;                   // the plot's top: dBV, or Vrms
    bool top_auto;
};
void fft_app_info(struct fft_info *i);
uint32_t fft_app_rev(void);  // changes when what fft_app_info reports does

// The work area (FFT_WORK_LEN floats in the upper RAM), lent to the X-Y view while the FFT is off; the spectrum is gone
float *fft_app_lend(void);

// Arrows: Left/Right move the cursor (and take the marker off the peak), Up/Down the top of the plot. True if used.
bool fft_app_key(int key, unsigned rep);

// Every main-loop pass: a capture when one is due (running: every 400 ms or a third of the loop time it cost; stopped:
// once per stop and setting)
void fft_app_poll(uint32_t now);

#endif
