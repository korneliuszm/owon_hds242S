// The arithmetic of OpenOSC's waveform commands on our 8-bit record (zoyi_scpi.c): windows and point reduction, the scaled
// bytes a client turns back into volts, min/max envelopes, and the fifteen measurements of WAV:MEAS?. Hardware-free
// (tests/test_zoyi_scpi.c, with zoyi_gui's own decoding as the model). docs/scpi.md "OpenOSC's desktop commands".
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

// WAV:VIEW?: the span's buckets from N drawn columns (min, max bytes), each the extremes of the columns its samples lie in:
// sample REF at column place AT (column c spans c to c + 1), PER columns a sample. False if one lies outside.
bool wav_columns(const uint8_t *cols, uint32_t n, uint8_t *dst, const struct wav_span *s, int32_t ref, float at, float per);
// The point modes, numbered as the preamble's type: one byte a point, a bucket's min and max bytes, or those and its mean
enum { WAV_STR, WAV_PEAK, WAV_MEAN };
// The mode a span is sent in: PEAK needs stride >= 2, MEAN stride >= 4 (its 4 bytes a bucket must not pass the input
// they're written over); a shorter stride sends the next mode down.
int wav_mode(int asked, uint32_t stride);
// The span's points into DST (the record's own start is fine: output never passes input) in MODE, from wav_mode: PEAK the
// min and max byte of each bucket, MEAN those and the mean of (byte - 128) x 256 as int16 LE, truncated toward zero
// (OpenOSC 54f4aeda); the bytes written: sent << mode. REC is the whole record up to its end.
uint32_t wav_extract(const int8_t *rec, uint8_t *dst, const struct wav_span *s, int mode);
void wav_blank(uint8_t *dst, uint32_t bytes, int mode);  // mid-scale for points that can't be read: MEAN's means 0
// WAV:ENV?: N samples as BUCKETS buckets of min and max (2 x buckets bytes); BUCKETS <= N / 2

// The fifteen readouts of WAV:MEAS?, volts and seconds; NAN where a value is not known. VDIV: volts per division at the
// probe tip, POS the channel's position in counts, RATE samples a second.
struct wav_meas {
    float v[15];  // frequency, Vpp, RMS, period, mean, min, max, AC RMS, duty, rising edges, reserved, counter, amplitude, top, bottom
    bool clipped, edge;
};
void wav_measure(const int8_t *rec, uint32_t first, uint32_t end, float rate, float vdiv, int pos, struct wav_meas *m);

// The same over a record read in pieces (our gateware's long ones): begin, every piece through levels, middle, every
// piece again through edges, end. deepread.h's deep_measure does it.
struct wav_acc {
    int lo, hi, pos;
    uint32_t n, at;
    int64_t sum;
    uint64_t sq;
    bool edges_on, high;
    float mid, band, prev, t_first, t_last;
    uint32_t edges, first_edge, last_edge, high_n, high_last;
    uint16_t hist[256];  // how often each count came, for top and base (topbase.h)
};
void wav_acc_begin(struct wav_acc *a, int pos);
void wav_acc_levels(struct wav_acc *a, const int8_t *rec, uint32_t n);
void wav_acc_middle(struct wav_acc *a);
void wav_acc_edges(struct wav_acc *a, const int8_t *rec, uint32_t n);
void wav_acc_end(const struct wav_acc *a, float rate, float vdiv, struct wav_meas *m);

#endif
