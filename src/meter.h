// Meter chip U15 on USART1 (PA2 TX, PA3 RX, 9600 8N1) and the input-path lines PB5-PB8, PD3, PD6.
// Evidence: Tools-Bench hds25s/docs/protocol.md, "Meter chip link"; stock routines cited in meter.c.
#ifndef METER_H
#define METER_H

#include <stdbool.h>
#include <stdint.h>

#include "meterfmt.h"

// U15's command 05 (AC V as frequency, from dbscrN's HDS2102S notes; toggled cleanly on this unit 2026-11-30, real
// readings with a signal untested). -DMETER_FREQ=OFF compiles it out and METER_FREQ is then refused.
#ifndef METER_FREQ_ENABLE
#define METER_FREQ_ENABLE 1
#endif

enum meter_link { METER_LINK_STARTING, METER_LINK_OK, METER_LINK_STALLED, METER_LINK_DOWN };

struct meter_reading {
    uint8_t raw[METER_FRAME_LEN];
    uint32_t seq;            // frame counter when it arrived
    struct meter_decoded d;  // raw decoded (meterfmt.h)
};

struct meter_stats {
    uint32_t frames, bad, acks, hb_repeats, line_errors;
    uint8_t last_ack, last_sent;
};

// After the FPGA is up: lines in volts, USART1; START runs U15's start sequence from meter_poll, else the
// meter waits suspended (U15 off) for meter_resume()
void meter_init(bool start);
void meter_poll(void);     // every main-loop pass, in every mode; never blocks for more than a byte time
void meter_gateware_again(void);  // reg 0xAA as last written, after the FPGA lost its registers
void meter_suspend(void);  // leaving the meter screen: volts, receive off; U15 off after stock's 300 s
void meter_resume(void);   // entering it: restart U15 if it was switched off, else the function it left in (current too)
// The function meter_resume() comes back to: the stored setting at boot. Current functions give DC V instead.
void meter_set_resume(enum meter_func f);
enum meter_func meter_saved_func(void);  // the function in use, or the one the meter screen comes back to
// Starts switching; false if refused (current without allow_current). Logs the change; cancels range requests.
bool meter_select(enum meter_func f, bool allow_current);
// Range requests are queued and sent once U15 is idle (500 ms after the last byte, as stock waits).
bool meter_range_step(void);  // U15 command 0x03, as stock's range key: manual, then the next range
bool meter_autorange(void);   // U15 command 0x06, as stock's Auto key
bool meter_manual(void);      // 0x03 only if the frames show autorange: manual at the present range
bool meter_seek_range(uint8_t range);  // 0x06, then 0x03 until the frames show this range in manual
bool meter_latest(struct meter_reading *r);  // false before the first frame
// The range above or below, by 0x03 until the frames show it in manual (U15 has no step down: it goes round). A call
// while one runs moves its goal on. *LABEL (UTF-8 ohm sign): the range now sought, NULL unless METER_NUDGE_SENT
enum meter_nudge { METER_NUDGE_SENT, METER_NUDGE_END, METER_NUDGE_NONE, METER_NUDGE_BUSY };  // END: none that way
enum meter_nudge meter_range_nudge(bool up, const char **label);

// The last frame the session took (not one left out while switching, settling or after a range change); seq 0 before
uint32_t meter_fed(struct meter_decoded *d);
void meter_session(struct meter_session *s);  // what the screen and :DMM:MEAS? show
void meter_hold(bool on);        // freezes the shown reading (stock's :DMM:HOLD sets only its own flag)
bool meter_rel(bool on);         // relative to the reading shown now; false without one
void meter_clear_stats(void);
// Auto hold (meterfmt.h): holds a reading that stays steady for a second, with a beep (the FPGA's buzzer register 0xAB
// for 100 ms); on turns the manual hold off. It stays on over a change of function. Never selects anything.
void meter_autohold(bool on);
void meter_autohold_release(void);  // let go of the held reading; the next steady one is taken
// Diode beep (Settings > Meter, off by default; meterfmt.h): in the diode test a short holds the beeper, a junction
// beeps once, a Schottky twice, each once after OL; never in hold, relative or auto hold
void meter_set_diode_beep(bool on);
bool meter_diode_beep(void);
void meter_stats(struct meter_stats *s);
enum meter_link meter_link(void);
enum meter_func meter_target(void);
bool meter_busy(void);       // starting, switching, seeking a range, or a range request waiting
bool meter_failed(void);     // the last switch or range seek didn't reach its target
bool meter_is_current(enum meter_func f);
bool meter_freq_enabled(void);  // METER_FREQ can be selected: AC V cycles on to frequency
const char *meter_func_name(enum meter_func f);

#endif
