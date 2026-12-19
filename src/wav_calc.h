// The arithmetic of OpenOSC's waveform commands on our 8-bit record (zoyi_scpi.c): windows and point reduction, the scaled
// bytes a client turns back into volts, min/max envelopes, and the fifteen measurements of WAV:MEAS?. Hardware-free
// (tests/test_wav_calc.c, with zoyi_gui's own decoding as the model). docs/scpi.md "OpenOSC's desktop commands".
//
// Our record holds signed counts, 25 to a division; OpenOSC's clients take 80/3 codes a division from the preamble
// (zoyi_gui: V/div = yinc x 80/3), so every sample is sent as round(count x 16/15) + 128 with yinc = V/div x 3/80.
#ifndef WAV_CALC_H
#define WAV_CALC_H

#include <stdbool.h>
#include <stdint.h>

// START..STOP (1-based; STOP 0 = the record's end) of SAMPLES, as at most POINTS points: every STRIDEth sample, or the
// min/max of each STRIDE-sample bucket. range: START..STOP lies in the record.
struct wav_span {
    uint32_t first, end, stride, sent;  // 0-based first, one past the last, samples per point, points sent
    bool range;
};
struct wav_span wav_span(uint32_t start, uint32_t stop, uint32_t points, uint32_t samples);

uint8_t wav_byte(int8_t count);  // the byte a client reads for a count

// The span's points into DST (the record's own start is fine: output never passes input). PEAK needs stride >= 2 and gives
// the min and the max byte of each bucket; the bytes written: sent, or 2 x sent. REC is the whole record up to its end.
uint32_t wav_extract(const int8_t *rec, uint8_t *dst, const struct wav_span *s, bool peak);
// WAV:ENV?: N samples as BUCKETS buckets of min and max (2 x buckets bytes); BUCKETS <= N / 2

// The fifteen readouts of WAV:MEAS?, volts and seconds; NAN where a value is not known. VDIV: volts per division at the
// probe tip, POS the channel's position in counts, RATE samples a second.
struct wav_meas {
    float v[15];  // frequency, Vpp, RMS, period, mean, min, max, AC RMS, duty, rising edges, reserved, counter, amplitude, top, bottom
    bool clipped, edge;
};
void wav_measure(const int8_t *rec, uint32_t first, uint32_t end, float rate, float vdiv, int pos, struct wav_meas *m);

#endif
