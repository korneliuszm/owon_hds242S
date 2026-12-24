// Trigger out (our gateware, FEATURES bit 8): a pulse for each trigger a capture takes, on the compensation terminal in
// place of its 1 kHz or on Gen Out in place of the generator, or the generator's cycle on the terminal. Nothing of it is
// stored: every start gives the 1 kHz and the generator back.
#ifndef TRIGOUT_H
#define TRIGOUT_H

#include <stdbool.h>
#include <stdint.h>

enum trigout_to { TRIGOUT_OFF, TRIGOUT_COMP, TRIGOUT_GEN };
// Done; not with this gateware or unit; refused: Gen Out is on, the pulse and the source both want the generator, or
// the trigger's kind isn't Edge or Nth edge
enum trigout_err { TRIGOUT_OK, TRIGOUT_NONE, TRIGOUT_ON, TRIGOUT_BOTH, TRIGOUT_KIND };
#define TRIGOUT_NS_MIN 8U       // the pulse, in clocks of 8 ns
#define TRIGOUT_NS_MAX 500000U
#define TRIGOUT_LEVELS 3U       // Gen Out's high level open-circuit: 1.8, 2.5, 3.3 V

enum trigout_err trigout_set(enum trigout_to to);  // Gen Out only while it is off; its output then switches the pulse
enum trigout_to trigout(void);
bool trigout_set_wave(bool wave);    // the terminal: the generator's cycle instead of the pulse
bool trigout_wave(void);
bool trigout_set_width(uint32_t ns); // rounded to a clock; false outside the limits
uint32_t trigout_width(void);
enum trigout_err trigout_set_level(unsigned i);  // refused while the pulse is on at Gen Out, as the polarity
unsigned trigout_level(void);
int trigout_level_mv(unsigned i);
enum trigout_err trigout_set_inverted(bool on);
bool trigout_inverted(void);
enum trigout_err trigout_source_gen(void);  // the generator's cycle as the trigger's source
const char *trigout_why(enum trigout_err e);  // a toast's words; "" for done
void trigout_poll(void);             // every main-loop pass: the generator's shape may have changed
void trigout_end(void);              // off, Gen Out's ramp down waited for (0.7 s): before a power-off, a hand-over, the tone
void trigout_lost(void);             // the gateware lost its registers: off, nothing written

void trigout_relocked(void);         // a lock cleared the gateware's registers of it: trigout_poll writes them again

#endif
