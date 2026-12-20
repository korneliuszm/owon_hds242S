// A windowed real FFT of the scope's 8-bit record: power per bin as the amplitude of a sine at the bin's centre, in counts
// squared. Hardware-free; the caller owns the buffers (fft_app.c keeps them in the HDS242S V12's upper RAM). Float only, no libm.
#ifndef FFT_H
#define FFT_H

#include <stdint.h>

#define FFT_MAX 4096U                    // the longest transform (real samples)
#define FFT_TABLE_LEN (FFT_MAX / 4U + 1U)  // the quarter-wave cosine table, floats
#define FFT_WORK_LEN (FFT_MAX + 2U)      // the work area, floats: n values in, bins 0 .. n/2 out

enum fft_window { FFT_HANN, FFT_BLACKMAN, FFT_RECT, FFT_WINDOWS };

// TW[k] = cos(2 pi k / FFT_MAX), k = 0 .. FFT_MAX / 4: every twiddle and window coefficient comes from it
void fft_table(float *tw);

// N (a power of two, 64 .. FFT_MAX) int8 samples: the mean taken out, the window applied, transformed in WORK
// (FFT_WORK_LEN floats). Afterwards fft_bin(WORK, k), k = 0 .. N/2, is bin k's power: A^2 of a sine of amplitude A (counts)
// at its centre. Returns the window's sum over N (its coherent gain times N), or 0 for a bad N.
float fft_run(const int8_t *x, unsigned n, enum fft_window w, float *work, const float *tw);
static inline float fft_bin(const float *work, unsigned k) { return work[2U * k]; }

// 10 log10 of P, dB; P <= 0 gives FFT_DB_FLOOR. Absolute error under 0.001 dB.
#define FFT_DB_FLOOR (-200.0f)
float fft_db(float p);
float fft_sqrt(float x);  // x >= 0

// The bin's frequency refined by the parabola through the dB values of the bins either side of K (a peak); *DELTA is
// the offset in bins (-0.5 .. 0.5) and the return value the level there, dB. K must be 1 .. nbins - 2 of WORK's bins.
float fft_peak_refine(const float *work, unsigned k, float *delta);

#endif
