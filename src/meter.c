#include "meter.h"

#include <stddef.h>

#include "beep.h"
#include "board.h"
#include "fpga.h"
#include "hot.h"
#include "hw.h"
#include "log.h"

#define POWER_STEP_MS 500U   // stock start: U15 on (reg 0xAA = 1), 500 ms, then 0xEE (08019C08)
#define SETTLE_MS 500U       // stock waits 500 ms after a function key (08034B38)
#define AUTO_SETTLE_MS 600U  // stock's :DMM:RANGE <label> waits 600 ms after 0x06 (08035FA0)
#define VERIFY_TIMEOUT_MS 3000U
#define MAX_STEPS 5          // 0x00 steps per switch: two at most (Ω -> diode), plus a full cycle when U15 ignores
                             // one (it did right after its start, 2026-11-30); an extra step only cycles on
#define SEEK_MAX_STEPS 8     // 0x03 steps per range seek: one into manual, then up to seven ranges (Ω)
#define LINK_DOWN_MS 2000U
#define CMD_STEP 0x00        // steps the sub-mode: DC -> AC, Ω -> continuity -> diode -> Ω
#define CMD_RANGE 0x03
#define CMD_AUTO 0x06
#define CMD_FREQ 0x05        // toggles AC V between voltage and frequency (dbscrN's HDS2102S notes); never sent unless
                             // METER_FREQ_ENABLE, only in AC V or to leave frequency
#define CMD_START 0xEE       // never 0xCC: stock sends it only for DMM calibration, and it upset U15 until power-off
// Stock keeps U15 on for a while after the meter screen: 300000 ticks (0803F5C4, likely ms), then clears reg
// 0xAA bit 0 from its loop outside the meter (08035A78). No byte is sent to stop it.
#define KEEPALIVE_MS 300000U
#define BEEP_MS 100U  // auto hold's beep: the buzzer register high this long, as stock's beep routine (0802E084)

// Line levels (1 = high) of the stock selector 08014174 cases, read from 08014070-08014280 with the
// wrappers' polarity: PB5, PB6, PB7 and PD6 go low on argument 1 (08014354/080142B4: PB8, PD3 go high).
struct pattern {
    uint8_t stock_case, pb5, pb6, pb7, pb8, pd6, pd3, fpga;
};
enum { PAT_NONE, PAT_V, PAT_MV, PAT_A, PAT_MA, PAT_OHM, PAT_CAP };
static const struct pattern patterns[] = {
    [PAT_V] = {0, 0, 1, 1, 1, 0, 0, 1},    // case 0 (08014280)
    [PAT_MV] = {1, 0, 1, 1, 0, 1, 0, 3},   // case 1 (0801410C): stock F3 in volts, likely 200 mV
    [PAT_A] = {2, 0, 0, 1, 1, 1, 0, 1},    // case 2 (08014070): current, frames fn 5 (A)
    [PAT_MA] = {3, 0, 0, 1, 1, 0, 1, 1},   // case 3 (080140D8): current, frames fn 7 (mA)
    [PAT_OHM] = {5, 0, 1, 0, 1, 0, 0, 3},  // case 5 (08014140)
    [PAT_CAP] = {6, 1, 0, 0, 1, 0, 0, 3},  // case 6 (080140A4)
};

static const uint8_t func_pattern[METER_FUNC_COUNT] = {
    [METER_DCV] = PAT_V,    [METER_ACV] = PAT_V,    [METER_DCMV] = PAT_MV,   [METER_ACMV] = PAT_MV,
    [METER_OHM] = PAT_OHM,  [METER_CONT] = PAT_OHM, [METER_DIODE] = PAT_OHM, [METER_CAP] = PAT_CAP,
    [METER_DCA] = PAT_A,    [METER_ACA] = PAT_A,    [METER_DCMA] = PAT_MA,   [METER_ACMA] = PAT_MA,
    [METER_FREQ] = PAT_V,
};

// --- receive (IRQ) -----------------------------------------------------------------------------------------

static enum { RX_IDLE, RX_MARK, RX_DATA, RX_CR, RX_LF } rx_state;
static uint8_t rx_buf[METER_FRAME_LEN];
static uint32_t rx_n;
static volatile uint8_t latest[METER_FRAME_LEN];
static volatile uint32_t frames, bad, acks, hb_repeats, hb_run, line_errors, last_frame_ms;
static volatile uint8_t last_ack;
static volatile bool latest_stale;  // from before a suspend: not shown (it flashed the current band, 2026-11-30)

static void publish(void) {
    latest_stale = false;
    if (frames && ((rx_buf[5] ^ latest[5]) & 0x10U) == 0) {  // byte 6 bit 4 repeats: a statistic only
        hb_repeats++;
        hb_run++;
    } else {
        hb_run = 0;
    }
    for (int i = 0; i < METER_FRAME_LEN; i++) latest[i] = rx_buf[i];
    last_frame_ms = board_millis();
    frames++;
}

void USART1_IRQHandler(void) {
    uint32_t stat = USART_STAT0(USART1);
    if (!(stat & (USART_STAT0_RBNE | USART_STAT0_ORERR))) return;
    uint8_t c = (uint8_t)USART_DATA(USART1);  // reading DATA after STAT0 clears the error flags too
    if (stat & (USART_STAT0_ORERR | USART_STAT0_FERR | USART_STAT0_NERR)) {
        line_errors++;
        if (rx_state != RX_IDLE) bad++;
        rx_state = RX_IDLE;
        return;
    }
    switch (rx_state) {
        case RX_IDLE:
            if (c == 0x66) {
                rx_state = RX_MARK;
            } else if (c == 0xBB || c == 0xEE) {  // acks only between frames (stock takes them anywhere)
                last_ack = c;
                acks++;
            }
            break;
        case RX_MARK:
            if (c == 0x20) {
                rx_state = RX_DATA;
                rx_n = 0;
            } else if (c != 0x66) {
                rx_state = RX_IDLE;
            }
            break;
        case RX_DATA:
            rx_buf[rx_n++] = c;
            if (rx_n == METER_FRAME_LEN) rx_state = RX_CR;
            break;
        case RX_CR:
            rx_state = c == 0x0D ? RX_LF : RX_IDLE;
            if (c != 0x0D) bad++;
            break;
        case RX_LF:
            if (c == 0x0A && rx_buf[7] == 0xAA && rx_buf[8] == 0x55) publish();
            else bad++;
            rx_state = RX_IDLE;
            break;
    }
}

// --- control (main context) --------------------------------------------------------------------------------

static enum { ST_STARTING, ST_SETTLE, ST_SEEK, ST_IDLE } state;
static enum { REQ_NONE, REQ_STEP, REQ_AUTO, REQ_MANUAL, REQ_SEEK, REQ_NUDGE } request;
static uint32_t state_ms, mark, holdoff_until, range0_tries, session_seq, fed_seq;
static struct meter_decoded fed;
static uint8_t cur_pattern, steps, last_sent, seek_want;
#define FROM_ANY 0xFF
static uint8_t seek_from = FROM_ANY;  // a nudge's first range: back there after others, U15 doesn't have the one sought
static bool seek_left;
static enum meter_func target, resume_func = METER_DCV;
static bool failed, suspended, freq_sent;
static struct meter_session session;
static uint16_t aa;  // reg 0xAA as last written (stock's shadow 2000194C+0x44): bit 0 U15 on, bit 1 function line
static uint32_t suspended_at, link_since;

static void write_aa(uint16_t v) {
    aa = v;
    fpga_write(FPGA_METER, v);
}

void meter_gateware_again(void) { fpga_write(FPGA_METER, aa); }

static void send(uint8_t b) {
    for (uint32_t i = 0; i < 200000U && !(USART_STAT0(USART1) & USART_STAT0_TBE); i++) {
    }
    USART_DATA(USART1) = b;
    last_sent = b;
}

static void pin(uint32_t port, uint32_t bit, uint8_t level) {
    if (level) GPIO_BOP(port) = bit;
    else GPIO_BC(port) = bit;
}

// Same order as stock, no delays between lines (08014070-08014280): PB7, PB6, PD6, PB5, reg 0xAA, PB8, PD3
static void apply_pattern(uint8_t p) {
    const struct pattern *s = &patterns[p];
    pin(GPIOB, GPIO_PIN_7, s->pb7);
    pin(GPIOB, GPIO_PIN_6, s->pb6);
    pin(GPIOD, GPIO_PIN_6, s->pd6);
    pin(GPIOB, GPIO_PIN_5, s->pb5);
    write_aa(s->fpga);
    pin(GPIOB, GPIO_PIN_8, s->pb8);
    pin(GPIOD, GPIO_PIN_3, s->pd3);
    cur_pattern = p;
}

static void enter(int s) {
    state = s;
    state_ms = board_millis();
}

static void snapshot(uint8_t out[METER_FRAME_LEN], uint32_t *seq) {
    uint32_t pm = __get_PRIMASK();
    __disable_irq();
    for (int i = 0; i < METER_FRAME_LEN; i++) out[i] = latest[i];
    *seq = frames;
    __set_PRIMASK(pm);
}

SLOW static void begin_switch(void) {
    uint8_t p = func_pattern[target];
    if (cur_pattern != p) apply_pattern(p);
    log_printf("meter: stock case %u for %s", patterns[cur_pattern].stock_case, meter_func_name(target));
    steps = 0;
    failed = false;
    freq_sent = false;
    mark = frames;
    enter(ST_SETTLE);
}

static void finish(bool ok, const char *why) {
    failed = !ok;
    log_printf("meter: %s %s after %u step(s)%s%s", meter_func_name(target), ok ? "reached" : "NOT reached", steps,
               why ? ": " : "", why ? why : "");
    holdoff_until = board_millis() + SETTLE_MS;
    enter(ST_IDLE);
}

// Waits SETTLE_MS and two fresh frames after each change, then steps the sub-mode with 0x00 until it matches.
static void settle(uint32_t now) {
    uint32_t seq;
    uint8_t raw[METER_FRAME_LEN];
    snapshot(raw, &seq);
    if (now - state_ms < SETTLE_MS || seq < mark + 2U) {
        if (now - state_ms > VERIFY_TIMEOUT_MS) finish(false, "no frames");
        return;
    }
    uint8_t fn = meterfmt_func_fn(target);
    if ((raw[0] >> 4) != fn) {
        if (now - state_ms > VERIFY_TIMEOUT_MS) finish(false, "frames show another function");
        return;
    }
    // 05 toggles, so one send per switch, then wait for the frames to show it (frequency needs a gate time)
    bool want_freq = target == METER_FREQ, is_freq = meterfmt_frame_is_freq(raw);
    bool sub_ok = meterfmt_frame_sub(raw) == meterfmt_func_sub(target);
    if (METER_FREQ_ENABLE && want_freq != is_freq && (is_freq || sub_ok)) {
        if (freq_sent) {
            if (now - state_ms > VERIFY_TIMEOUT_MS) finish(false, "05 didn't change the reading");
            return;
        }
        send(CMD_FREQ);
        freq_sent = true;
        log_printf("meter: sent 05 (%s)", want_freq ? "to frequency" : "back to voltage");
        mark = seq;
        enter(ST_SETTLE);
        return;
    }
    if (fn == 0xE || meterfmt_frame_sub(raw) == meterfmt_func_sub(target)) {
        finish(true, NULL);
    } else if (steps >= MAX_STEPS) {
        finish(false, "sub-mode didn't follow");
    } else {
        send(CMD_STEP);
        steps++;
        log_printf("meter: sent 00 (step %u)", steps);
        mark = seq;
        enter(ST_SETTLE);
    }
}

// Range seek, as stock's :DMM:RANGE <label> (08035F64: 0x06, 600 ms, then n x 0x03), but checked against
// the frames instead of counting: U15's first 0x03 after 0x06 only leaves autorange (protocol.md).
static void seek(uint32_t now) {
    uint32_t seq;
    uint8_t raw[METER_FRAME_LEN];
    struct meter_decoded d;
    snapshot(raw, &seq);
    uint32_t wait = steps ? SETTLE_MS : AUTO_SETTLE_MS;
    if (now - state_ms < wait || seq < mark + 2U) {
        if (now - state_ms > VERIFY_TIMEOUT_MS) finish(false, "no frames during range seek");
        return;
    }
    meterfmt_decode(raw, &d);
    if (d.func != target) {
        finish(false, "function changed during range seek");
    } else if (steps && d.range == seek_want && !d.autorange) {
        log_printf("meter: range %u (%s) reached", seek_want, d.range_label);
        finish(true, NULL);
    } else if (steps >= SEEK_MAX_STEPS) {
        finish(false, "range didn't follow");
    } else if (seek_left && d.range == seek_from) {
        finish(false, "no such range, back at the first");
    } else {
        if (d.range != seek_from) seek_left = seek_from != FROM_ANY;
        send(CMD_RANGE);
        steps++;
        log_printf("meter: sent 03 (seek range %u, at %u, step %u)", seek_want, d.range, steps);
        mark = seq;
        enter(ST_SEEK);
    }
}

static void run_request(uint32_t now) {
    if (request == REQ_NONE || (int32_t)(now - holdoff_until) < 0) return;
    uint32_t seq;
    uint8_t raw[METER_FRAME_LEN];
    struct meter_decoded d;
    snapshot(raw, &seq);
    meterfmt_decode(raw, &d);
    int req = request;
    request = REQ_NONE;
    switch (req) {
        case REQ_STEP:
            if (d.fn == 0x1 || d.fn == 0x7) {  // stock skips mV and mA (080351A8)
                log_printf("meter: no range step in fn %X", d.fn);
                return;
            }
            send(CMD_RANGE);
            meterfmt_session_clear_range(&session);  // a range chosen by hand starts the statistics again (owner)
            break;
        case REQ_MANUAL:
            if (!d.autorange) {
                log_printf("meter: manual already");
                return;
            }
            send(CMD_RANGE);
            break;
        case REQ_AUTO:
            send(CMD_AUTO);
            break;
        case REQ_SEEK:
            send(CMD_AUTO);
            log_printf("meter: sent 06, seeking range %u", seek_want);
            meterfmt_session_clear_range(&session);
            seek_from = FROM_ANY;
            seek_left = false;
            steps = 0;
            failed = false;
            mark = seq;
            enter(ST_SEEK);
            return;
        case REQ_NUDGE:  // no 0x06 first: from the range the reading is in
            send(CMD_RANGE);
            log_printf("meter: sent 03, range %u to %u", d.range, seek_want);
            meterfmt_session_clear_range(&session);
            seek_from = d.range;
            seek_left = false;
            steps = 1;
            failed = false;
            mark = seq;
            enter(ST_SEEK);
            return;
        default:
            return;
    }
    holdoff_until = now + SETTLE_MS;
    log_printf("meter: sent %02X", last_sent);
}

// Stock 080199F8-08019A36: in fn 1 or 7 at range 0 it sends 0x03 and waits 500 ms; capped here.
static void range0_rule(uint32_t now) {
    uint32_t seq;
    uint8_t raw[METER_FRAME_LEN];
    snapshot(raw, &seq);
    uint8_t fn = raw[0] >> 4;
    if (!seq || seq == mark || (int32_t)(now - holdoff_until) < 0) return;
    mark = seq;
    if ((fn != 0x1 && fn != 0x7) || (raw[0] & 0x0F) != 0) {
        range0_tries = 0;
        return;
    }
    if (range0_tries >= 5U) return;
    range0_tries++;
    send(CMD_RANGE);
    holdoff_until = now + SETTLE_MS;
    log_printf("meter: fn %X at range 0, sent 03 as stock does (%lu)", fn, (unsigned long)range0_tries);
}

// Frames taken while switching or within SETTLE_MS after any change skip the reading and statistics:
// they showed half-switched values (owner, 2026-11-29: 0.000 Ω in min/max after switching to ohms).
static struct meter_rangewatch rangewatch;  // reset wherever the session is
static const uint16_t autohold_beep[] = {BEEP_MS};

// A frame into the session: held on a steady reading in auto hold (with a beep), else shown as it is
static void feed(const struct meter_decoded *d, uint32_t now) {
    if (!session.autohold) meterfmt_session_feed(&session, d);
    else if (meterfmt_session_feed_auto(&session, d, now)) beep_play(autohold_beep, 1, now);
}

// Diode beep (meterfmt.h; OpenOSC 5fb025e's patterns at our beeper's one pitch): a short holds the tone, refreshed by
// each frame and ending DIODE_HOLD_MS after the last, so it never stays on; a junction one beep, a Schottky two
#define DIODE_HOLD_MS 1200U
static const uint16_t diode_hold[] = {DIODE_HOLD_MS};
static const uint16_t diode_junction[] = {120};
static const uint16_t diode_schottky[] = {90, 90, 90};
static bool diode_on;  // Settings > Meter > Diode beep
static bool diode_holding;
static struct meter_diode diode = {MD_NONE, 0, true};

static void diode_cancel(void) {
    meterfmt_diode_reset(&diode);
    if (diode_holding) beep_stop();
    diode_holding = false;
}

// A fresh frame the session took. Nothing sounds in hold, relative or auto hold (which beeps itself)
static void diode_frame(const struct meter_decoded *d, uint32_t now) {
    if (!diode_on) return;
    bool applicable = !session.hold && !session.rel && !session.autohold;
    enum meter_diode_tone tone = meterfmt_diode_update(&diode, d, applicable);
    if (meterfmt_diode_shorting(&diode)) {
        beep_play(diode_hold, 1, now);
        diode_holding = true;
        meterfmt_diode_played(&diode);
        return;
    }
    if (diode_holding) {  // the short ended: silence before anything else
        beep_stop();
        diode_holding = false;
        return;
    }
    if (tone == MD_TONE_JUNCTION) beep_play(diode_junction, 1, now);
    else if (tone == MD_TONE_SCHOTTKY) beep_play(diode_schottky, 3, now);
    else return;
    meterfmt_diode_played(&diode);
}

void meter_set_diode_beep(bool on) {
    if (!on) diode_cancel();
    diode_on = on;
}
bool meter_diode_beep(void) { return diode_on; }

static void update_session(uint32_t now) {
    uint32_t seq;
    uint8_t raw[METER_FRAME_LEN];
    struct meter_decoded d;
    snapshot(raw, &seq);
    if (!seq || seq == session_seq) return;
    session_seq = seq;
    if (state != ST_IDLE || (int32_t)(now - holdoff_until) < 0) {
        diode_cancel();  // a switch: the next function starts armed
        return;
    }
    meterfmt_decode(raw, &d);
    if (meterfmt_rangewatch(&rangewatch, &d)) {  // U15 changed range itself: its first frame can be false
        log_printf("meter: range now %u (%s), frame left out", d.range, d.range_label);
        return;
    }
    feed(&d, now);
    diode_frame(&d, now);
    fed = d;
    fed_seq = seq;
}

void meter_poll(void) {
    uint32_t now = board_millis();
    if (suspended) {
        if ((aa & 1U) && now - suspended_at >= KEEPALIVE_MS) {
            write_aa(aa & ~1U);
            log_printf("meter: U15 off (reg 0xAA = %u), %u s after leaving the meter", aa, KEEPALIVE_MS / 1000U);
        }
        return;
    }
    update_session(now);
    switch (state) {
        case ST_STARTING:
            if (now - state_ms >= POWER_STEP_MS) {
                send(CMD_START);
                log_printf("meter: sent EE after %lu ms, %lu frames so far", (unsigned long)(now - state_ms), (unsigned long)frames);
                begin_switch();
            }
            break;
        case ST_SETTLE:
            settle(now);
            break;
        case ST_SEEK:
            seek(now);
            break;
        case ST_IDLE:
            if (request != REQ_NONE) run_request(now);
            else range0_rule(now);
            break;
    }
}

// U15 on (reg 0xAA bit 0), then EE after 500 ms and the function from meter_poll, as stock's 08019C08(1)
SLOW static void start_u15(void) {
    write_aa(aa | 1U);
    cur_pattern = PAT_NONE;  // the first switch rewrites every line
    link_since = board_millis();
    log_printf("meter: U15 on (reg 0xAA = %u), start sequence begins", aa);
    enter(ST_STARTING);
}

SLOW void meter_init(bool start) {
    RCU_APB2EN |= RCU_APB2_PA;
    RCU_APB2EN |= RCU_APB2_PB;
    RCU_APB2EN |= RCU_APB2_PD;
    RCU_APB1EN |= RCU_APB1_USART1;
    write_aa(0);  // U15 off, as stock's boot writes it (fpga-registers.md, boot step 6)
    // Latches first (volts, stock's boot function 0), then outputs, push-pull 2 MHz as stock (080387B2)
    const struct pattern *s = &patterns[PAT_V];
    pin(GPIOB, GPIO_PIN_5, s->pb5);
    pin(GPIOB, GPIO_PIN_6, s->pb6);
    pin(GPIOB, GPIO_PIN_7, s->pb7);
    pin(GPIOB, GPIO_PIN_8, s->pb8);
    pin(GPIOD, GPIO_PIN_6, s->pd6);
    pin(GPIOD, GPIO_PIN_3, s->pd3);
    gpio_config(GPIOB, GPIO_PIN_5 | GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8, GPIO_OUT_PP | GPIO_2MHZ);
    gpio_config(GPIOD, GPIO_PIN_3 | GPIO_PIN_6, GPIO_OUT_PP | GPIO_2MHZ);
    cur_pattern = PAT_NONE;

    usart_init(USART1, 9600U);
    gpio_config(GPIOA, GPIO_PIN_2, GPIO_AF_PP | GPIO_50MHZ);
    gpio_config(GPIOA, GPIO_PIN_3, GPIO_IN_FLOATING);

    target = METER_DCV;
    meterfmt_session_reset(&session, METER_FUNC_COUNT);
    meterfmt_rangewatch_reset(&rangewatch);
    if (start) {
        NVIC_SetPriority(USART1_IRQn, IRQ_PRIO);
        NVIC_EnableIRQ(USART1_IRQn);
        start_u15();
    } else {
        suspended = true;  // another screen first: U15 stays off until the meter is entered
        log_printf("meter: lines in volts, U15 off until the meter screen");
    }
}

// What the meter screen comes back to from another screen: the same function, current too (owner, 2026-12-03:
// chosen by its key before leaving), frequency as AC V (U15 may have been switched off)
static enum meter_func resume_of(enum meter_func f) { return f == METER_FREQ ? METER_ACV : f; }

// Leaving the meter: volts first (never a shunt across the leads while another screen shows), then stop
// receiving, as stock's :MODe disables the USART1 RX interrupt (0801C3D0). U15 stays on for KEEPALIVE_MS.
SLOW void meter_suspend(void) {
    if (suspended) return;
    resume_func = resume_of(target);
    bool unstarted = state == ST_STARTING;  // EE not sent yet; begin_switch changes the state
    if (target != METER_DCV || cur_pattern != PAT_V) {
        target = METER_DCV;
        begin_switch();  // applies the volts lines at once
    }
    if (unstarted) write_aa(aa & ~1U);  // off after the volts lines, whose write turns U15 on: re-entry starts it afresh
    request = REQ_NONE;
    diode_cancel();
    NVIC_DisableIRQ(USART1_IRQn);
    suspended = true;
    suspended_at = board_millis();
    log_printf("meter: suspended in %s (pins: stock case %u), back to %s", meter_func_name(target),
               patterns[cur_pattern].stock_case, meter_func_name(resume_func));
}

// Back to the meter: U15 restarted if the keep-alive ran out, else the last function again (current only if it was
// selected when the meter screen was left; never from the stored setting)
SLOW void meter_resume(void) {
    if (!suspended) return;
    suspended = false;
    rx_state = RX_IDLE;
    latest_stale = true;
    target = resume_func;
    meterfmt_session_restart(&session, METER_FUNC_COUNT);
    meterfmt_rangewatch_reset(&rangewatch);
    NVIC_SetPriority(USART1_IRQn, IRQ_PRIO);
    NVIC_EnableIRQ(USART1_IRQn);
    if (!(aa & 1U)) {
        start_u15();
        return;
    }
    link_since = board_millis();
    log_printf("meter: resumed, U15 still on");
    begin_switch();  // checks the frames and steps the sub-mode back if needed
}

// The stored setting (settings.c): a current function is never taken up again, DC V instead (owner, 2026-11-30)
void meter_set_resume(enum meter_func f) {
    resume_func = f >= METER_FUNC_COUNT || meterfmt_is_current(f) ? METER_DCV : resume_of(f);
}

enum meter_func meter_saved_func(void) { return suspended ? resume_func : target; }

bool meter_is_current(enum meter_func f) { return meterfmt_is_current(f); }
bool meter_freq_enabled(void) { return METER_FREQ_ENABLE; }

SLOW bool meter_select(enum meter_func f, bool allow_current) {
    if (f >= METER_FUNC_COUNT) return false;
    if (suspended) {  // the screen must show what is selected, current above all
        log_printf("meter: refused %s outside the meter screen", meter_func_name(f));
        return false;
    }
    if (f == METER_FREQ && !METER_FREQ_ENABLE) {
        log_printf("meter: refused %s, command 05 not enabled in this build", meter_func_name(f));
        return false;
    }
    if (meter_is_current(f) && !allow_current) {
        log_printf("meter: refused %s without an explicit current key", meter_func_name(f));
        return false;
    }
    log_printf("meter: select %s (was %s)", meter_func_name(f), meter_func_name(target));
    target = f;
    request = REQ_NONE;
    meterfmt_session_restart(&session, session.func);  // hold, relative and statistics end with the function (auto hold stays)
    meterfmt_rangewatch_reset(&rangewatch);
    if (state >= ST_SETTLE) begin_switch();  // during the start sequence it's taken up afterwards
    return true;
}

static bool queue(int req) {
    if (suspended) return false;
    if (target == METER_FREQ) {  // no range in frequency; U15's reply to 03 or 06 there is unknown
        log_printf("meter: no range request in %s", meter_func_name(target));
        return false;
    }
    if (req == REQ_STEP && (target == METER_DCMV || target == METER_ACMV || target == METER_DCMA ||
                            target == METER_ACMA || target == METER_DIODE || target == METER_CONT || target == METER_CAP)) {
        log_printf("meter: no range step in %s", meter_func_name(target));
        return false;
    }
    request = req;
    return true;
}

bool meter_range_step(void) { return queue(REQ_STEP); }
bool meter_autorange(void) { return queue(REQ_AUTO); }
bool meter_manual(void) { return queue(REQ_MANUAL); }

bool meter_seek_range(uint8_t range) {
    if (range > 7U) return false;
    seek_want = range;
    return queue(REQ_SEEK);
}

enum meter_nudge meter_range_nudge(bool up, const char **label) {
    *label = NULL;
    if (meterfmt_range_next(target, 1, true) == METER_RANGE_NONE) return METER_NUDGE_NONE;
    struct meter_reading r;
    bool seeking = state == ST_SEEK || request == REQ_SEEK || request == REQ_NUDGE;
    if (suspended || (state != ST_IDLE && state != ST_SEEK) || !meter_latest(&r) || r.d.func != target) return METER_NUDGE_BUSY;
    int next = meterfmt_range_next(target, seeking ? seek_want : r.d.range, up);
    if (next < 0) return METER_NUDGE_END;
    seek_want = (uint8_t)next;
    *label = meterfmt_range_label(target, seek_want);
    if (state != ST_SEEK) {
        request = REQ_NUDGE;
        return METER_NUDGE_SENT;
    }
    request = REQ_NONE;  // the seek under way takes the new goal, with all its steps again
    if (steps) steps = 1;
    seek_from = FROM_ANY;
    seek_left = false;
    return METER_NUDGE_SENT;
}

bool meter_latest(struct meter_reading *r) {
    snapshot(r->raw, &r->seq);
    if (!r->seq || latest_stale) return false;
    meterfmt_decode(r->raw, &r->d);
    return true;
}

uint32_t meter_fed(struct meter_decoded *d) {
    *d = fed;
    return fed_seq;
}

void meter_session(struct meter_session *s) { *s = session; }

SLOW void meter_hold(bool on) {
    if (session.hold != on) log_printf("meter: hold %s", on ? "on" : "off");
    meterfmt_session_hold(&session, on);
}

SLOW bool meter_rel(bool on) {
    bool ok = meterfmt_session_rel(&session, on);
    log_printf("meter: relative %s%s", on ? "on" : "off", ok ? "" : " refused (no reading)");
    return ok;
}

void meter_clear_stats(void) { meterfmt_session_clear_stats(&session); }

SLOW void meter_autohold(bool on) {
    if (session.autohold != on) log_printf("meter: auto hold %s", on ? "on" : "off");
    meterfmt_session_autohold(&session, on);
}

void meter_autohold_release(void) { meterfmt_session_autohold_release(&session); }

void meter_stats(struct meter_stats *s) {
    s->frames = frames;
    s->bad = bad;
    s->acks = acks;
    s->hb_repeats = hb_repeats;
    s->line_errors = line_errors;
    s->last_ack = last_ack;
    s->last_sent = last_sent;
}

// Frames from before the last (re)start don't count; until a new one comes it is STARTING for LINK_DOWN_MS
enum meter_link meter_link(void) {
    uint32_t now = board_millis();
    if (!frames || (int32_t)(last_frame_ms - link_since) < 0) {
        return state == ST_STARTING || now - link_since < LINK_DOWN_MS ? METER_LINK_STARTING : METER_LINK_DOWN;
    }
    if (now - last_frame_ms > LINK_DOWN_MS) return METER_LINK_DOWN;
    return METER_LINK_OK;  // byte 6 bit 4 isn't a per-frame heartbeat (same for seconds): frame timing only
}

enum meter_func meter_target(void) { return target; }
bool meter_busy(void) { return state != ST_IDLE || request != REQ_NONE; }
bool meter_failed(void) { return failed; }
const char *meter_func_name(enum meter_func f) { return meterfmt_func_name(f); }
