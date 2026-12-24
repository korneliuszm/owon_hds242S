// The meter's 4-20 mA current loop (OpenOSC b8a6df53, its measurement/dmm/current_loop): mA DC mapped onto a
// transmitter's span, as a percentage and a value in engineering units, with OPEN, LOW, HIGH and NAMUR NE43's FAULT
// bands. A view over mA DC: it selects nothing itself (meter_ui.c). Hardware-free (tests/test_meterloop.c).
#ifndef METERLOOP_H
#define METERLOOP_H

#include <stdbool.h>
#include <stdint.h>

#define METERLOOP_MIN (-1000000)  // the ends' limits in tenths: -100000.0 to 100000.0
#define METERLOOP_MAX 1000000
#define METERLOOP_F_ZERO 0x01U    // 0-20 mA input (else 4-20 mA)
#define METERLOOP_F_SQRT 0x02U    // square-root transfer (differential-pressure flow)
#define METERLOOP_F_NAMUR 0x04U   // NAMUR NE43's FAULT LO and FAULT HI (4-20 mA only)
#define METERLOOP_F_SCALED 0x08U  // the mapped value in the big digits, the mA in the state row
#define METERLOOP_F_WHOLE 0x10U   // whole units: the ends and the value without a decimal
#define METERLOOP_F_ALL 0x1FU
#define METERLOOP_UNITS 16        // Auto, %, °F, ... kW: OpenOSC's LoopUnit order (its SCPI index)
#define METERLOOP_PRESETS 12      // Custom, then OpenOSC's eleven

// The settings, OpenOSC's CurrentLoopSettings: the values at the span's bottom (4 or 0 mA) and at 20 mA in tenths;
// low above high maps an inverse loop
struct meterloop {
    int32_t low, high;
    uint8_t unit, flags;
};
#define METERLOOP_DEFAULT {0, 1000, 0, 0}  // 0.0..100.0, Auto (shows %), linear 4-20 mA, NAMUR off, mA in the digits

enum meterloop_state { METERLOOP_IN, METERLOOP_OPEN, METERLOOP_LOW, METERLOOP_HIGH, METERLOOP_FAULT_LO, METERLOOP_FAULT_HI };

struct meterloop_out {
    uint8_t state;  // enum meterloop_state
    float percent;  // of the span after the transfer (linear: below 0 and above 100 outside it)
    float value;    // mapped onto low..high, in units
};

bool meterloop_valid(const struct meterloop *c);
void meterloop_eval(const struct meterloop *c, float ma, struct meterloop_out *o);
int32_t meterloop_align(const struct meterloop *c, int32_t tenths);  // clamped, rounded to whole units if so set
void meterloop_set_whole(struct meterloop *c, bool on);              // on also rounds both ends
int meterloop_preset(const struct meterloop *c);                     // the preset matching ends, unit, resolution; 0 Custom
void meterloop_set_preset(struct meterloop *c, int p);               // 1..: its ends, unit and resolution; 0 keeps all
const char *meterloop_tag(const struct meterloop_out *o);            // "OPEN", "LOW", ... "" in span

// Names in the UI fonts (menu choices, units without a space) and OpenOSC's for SCPI (UTF-8 degree, its spacing)
extern const char *const meterloop_unit_names[METERLOOP_UNITS + 1], *const meterloop_preset_names[METERLOOP_PRESETS + 1];
extern const char *const meterloop_scpi_units[METERLOOP_UNITS + 1], *const meterloop_scpi_presets[METERLOOP_PRESETS + 1];

// The state row's text in the UI fonts: the value and unit and the percentage ("122.0°F 50.0%", "50.0%"), or the mA when
// the digits show the value ("12.000mA 50.0%"; MA as the meter shows it), then the tag; OPEN alone
void meterloop_text(char *out, int cap, const struct meterloop *c, const struct meterloop_out *o, const char *ma);
// The mapped value alone at the resolution ("122.0", "1250") and its unit ("" none): the big digits with SCALED
void meterloop_value(char *out, int cap, const struct meterloop *c, const struct meterloop_out *o);
const char *meterloop_unit(const struct meterloop *c);

#endif
