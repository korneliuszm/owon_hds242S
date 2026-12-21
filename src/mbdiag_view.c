#include "mbdiag.h"
#include "keys.h"
#include "log.h"
#include "ui/fonts.h"

enum page { HOME, DEVICE, TIMING, MAP, REG, ERRORS, FRAMES, EVENT, OPTIONS, CONFIRM, COUNTS, COVERAGE };
static enum page page, parent, history;
static unsigned row, selected, reg_index, option;
static bool frozen;
static struct mb_event detail, snapshot[MB_ERRORS];
static unsigned saved;
bool mb_visible;

static unsigned visible_id(void) {
    return parent == DEVICE && selected < mb.devices ? mb.dev[selected].id : mb_opt.id;
}
static bool event_ok(const struct mb_event *e) {
    return (!visible_id() || visible_id() == e->data[0]) && (!mb_opt.fc || mb_opt.fc == (e->data[1] & 127));
}
static const struct mb_event *event(unsigned i) {
    if (frozen) return snapshot + i;
    if (page == FRAMES) return mb.recent + (mb.recent_head + MB_FRAMES - 1 - i) % MB_FRAMES;
    return mb.err + (mb.head + MB_ERRORS - 1 - i) % MB_ERRORS;
}
static unsigned count(void) {
    if (page == HOME) return mb.devices;
    if (page == MAP) return mb.regs;
    if (page == OPTIONS) return 11;
    return frozen ? saved : page == FRAMES ? mb.recent_count : mb.errors;
}
static bool include(unsigned i) {
    if (page == HOME) {
        if (mb_opt.id && mb.dev[i].id != mb_opt.id) return false;
        if (!mb_opt.fc) return true;
        for (unsigned j = 0; j < 10; j++)
            if (mb_codes[j] == mb_opt.fc) return mb.dev[i].fc[j] != 0;
        return mb.dev[i].fc[10] != 0;
    }
    if (page == MAP) {
        const struct mb_reg *r = mb.reg + i;
        return (!visible_id() || visible_id() == r->id) && r->input == mb_opt.input &&
               (!mb_opt.changed || !r->baseline || r->base != r->value);
    }
    return page == OPTIONS || event_ok(event(i));
}
static unsigned nth(unsigned n) {
    for (unsigned i = 0; i < count(); i++)
        if (include(i) && !n--) return i;
    return count();
}
static void go(enum page next) {
    page = next;
    row = 0;
}
void mb_open(void) {
    if (mb.state == MB_OFF && !mb_start()) return;
    mb_visible = true;
    mb_home();
}
void mb_home(void) {
    frozen = false;
    go(HOME);
}
static void adjust(int dir) {
    unsigned *opts[] = {&mb_opt.id, &mb_opt.fc, &mb_opt.input, &mb_opt.format, &mb_opt.reference, &mb_opt.changed};
    unsigned max[] = {248, 128, 2, 3, 2, 2};
    if (row < 6) {
        unsigned *v = opts[row];
        *v = (*v + max[row] + dir) % max[row];
    }
}
void mb_key(int key) {
    if (page == CONFIRM && key != KEY_F1 && key != KEY_BACK) return;
    if (key == KEY_PLAY) {
        if (mb_active())
            mb_set(MB_HOLD);
        else if (mb.state == MB_HOLD)
            mb_set(MB_WAIT);
        return;
    }
    if (key == KEY_BACK) {
        if (page == HOME)
            mb_visible = false;
        else if (page == EVENT)
            go(history);
        else if (page == REG)
            go(MAP);
        else if (page == TIMING || page == COUNTS)
            go(DEVICE);
        else if (page == MAP || page == ERRORS || page == FRAMES)
            go(parent);
        else
            go(HOME);
        return;
    }
    if (page == CONFIRM) {
        if (key == KEY_F1) {
            if (option == 7)
                mb_start();
            else
                mb.errors = mb.head = 0;
            frozen = false;
            go(HOME);
        }
        return;
    }
    if (page == OPTIONS) {
        if (key == KEY_LEFT || key == KEY_RIGHT) adjust(key == KEY_LEFT ? -1 : 1);
        if (key == KEY_F1) {
            if (row < 6)
                adjust(1);
            else if (row == 6) {
                mb_baseline();
                go(HOME);
            } else if (row == 7) {
                option = row;
                go(CONFIRM);
            } else if (row == 8) {
                mb_set(MB_STOPPED);
                go(HOME);
            } else if (row == 9)
                go(COVERAGE);
            else
                mb_visible = false;
            return;
        }
    }
    if (page == HOME || page == MAP || page == ERRORS || page == FRAMES || page == OPTIONS) {
        if (nth(row) == count()) row = 0;
        unsigned step = (key == KEY_LEFT || key == KEY_RIGHT) ? (page == HOME ? 5 : 9) : 1;
        if (key == KEY_UP || (page != OPTIONS && key == KEY_LEFT)) row = row < step ? 0 : row - step;
        if (key == KEY_DOWN || (page != OPTIONS && key == KEY_RIGHT)) {
            while (step-- && nth(row + 1) < count())
                row++;
        }
    }
    if (page == HOME || page == DEVICE) {
        parent = page;
        frozen = false;
        if (key == KEY_F1 && page == HOME && nth(row) < mb.devices) {
            selected = nth(row);
            go(DEVICE);
        } else if (key == KEY_F1 && page == DEVICE)
            go(FRAMES);
        else if (key == KEY_F2)
            go(ERRORS);
        else if (key == KEY_F3)
            go(MAP);
        else if (key == KEY_F4)
            go(page == HOME ? OPTIONS : TIMING);
        else if (key == KEY_RIGHT && page == DEVICE)
            go(COUNTS);
    } else if (page == MAP) {
        if (key == KEY_F1 && nth(row) < mb.regs) {
            reg_index = nth(row);
            go(REG);
        }
        if (key == KEY_F2) mb_opt.format = (mb_opt.format + 1) % 3;
        if (key == KEY_F3) {
            if (!mb.baseline) mb_baseline();
            mb_opt.changed ^= 1;
            row = 0;
        }
        if (key == KEY_F4) {
            mb_opt.input ^= 1;
            row = 0;
        }
    } else if (page == ERRORS || page == FRAMES) {
        if (key == KEY_F1 && nth(row) < count()) {
            history = page;
            detail = *event(nth(row));
            go(EVENT);
        }
        if (key == KEY_F2) {
            frozen = false;
            go(OPTIONS);
        }
        if (key == KEY_F3) {
            if (!frozen) {
                saved = count();
                for (unsigned i = 0; i < saved; i++)
                    snapshot[i] = *event(i);
            }
            frozen = !frozen;
            row = 0;
        }
        if (key == KEY_F4 && page == ERRORS) {
            option = 10;
            go(CONFIRM);
        }
    }
}
static const char *reason(unsigned f) {
    if (f & MB_OVERFLOW) return "Overflow";
    if (f & MB_CUT) return "Cut";
    if (f & MB_SHORT) return "Short";
    if (f & MB_CRC) return "CRC";
    if (f & MB_PAR) return "Parity";
    if (f & MB_FRAME) return "Framing";
    if (f & MB_GAP) return "Frame gap";
    if (f & MB_LENGTH) return "Length/ID";
    if (f & MB_EXCEPTION) return "Exception";
    return f & MB_UNKNOWN ? "Unknown" : "OK";
}
// One local line at a time. Painting each LCD band must not change the session or selection.
#define LINE(i, c, ...)                                                                                                \
    do {                                                                                                               \
        char b[53];                                                                                                    \
        b[log_format(b, sizeof b - 1, __VA_ARGS__)] = 0;                                                               \
        gfx_text(5, 5 + 18 * (i), b, &font_fixed_small, c);                                                            \
    } while (0)
#define TEXT(i, ...) LINE(i, UI_TEXT, __VA_ARGS__)
#define BTN(s) LINE(12, UI_ACCENT, "%s", s)
static void draw_list(unsigned start, unsigned rows) {
    unsigned n = row / rows * rows;
    for (unsigned j = 0; j < rows; j++, n++) {
        unsigned i = nth(n);
        if (i >= count()) break;
        unsigned y = start + j;
        if (row == n) gfx_fill(2, 18 * y + 1, 316, 16, UI_SELECT);
        if (page == HOME) {
            const struct mb_device *d = mb.dev + i;
            if (d->pairs)
                TEXT(y, "%3u %9u %8u %8u %9u", d->id, d->frames, d->crc, d->exceptions, (unsigned)(d->sum / d->pairs));
            else
                TEXT(y, "%3u %9u %8u %8u         -", d->id, d->frames, d->crc, d->exceptions);
        } else if (page == MAP) {
            const struct mb_reg *r = mb.reg + i;
            char val[12] = "-";
            if (r->reads) {
                if (mb_opt.format == 0) val[log_format(val, 11, "%u", r->value)] = 0;
                if (mb_opt.format == 1) val[log_format(val, 11, "%d", (int16_t)r->value)] = 0;
                if (mb_opt.format == 2) val[log_format(val, 11, "%04X", r->value)] = 0;
            }
            unsigned addr = r->offset;
            if (mb_opt.reference && addr < 9999) addr += r->input ? 30001 : 40001;
            TEXT(y, "%3u %c%5u %7s %9u %c %s", r->id, addr == r->offset ? '@' : ' ', addr, val, r->changes, r->source,
                 mb.baseline && !r->baseline ? "NEW" : "");
        } else {
            const struct mb_event *e = event(i);
            TEXT(y, "%9u %3u%c %02X  %-12s %02X", e->ms, e->data[0],
                 (e->flags & ~(MB_EXCEPTION | MB_UNKNOWN)) ? '?' : ' ', e->data[1], reason(e->flags), e->data[2]);
        }
    }
}
void mb_draw(void) {
    static const char *const titles[] = {"MODBUS RTU", "DEVICE", "TIMING",  "REGISTER MAP", "REGISTER",  "ERRORS",
                                         "FRAMES",     "EVENT",  "OPTIONS", "CONFIRM",      "FUNCTIONS", "CAPTURE"};
    static const char *const formats[] = {"UINT16", "INT16", "HEX"};
    gfx_clear(UI_BG);
    gfx_fill(0, 0, 320, 18, UI_PANEL);
    gfx_fill(0, 215, 320, 25, UI_PANEL);
    LINE(0, UI_ACCENT, "%-15s %-8s %us %s", titles[page], mb_states[mb.state], (unsigned)(mb.active / 1000000),
         mb.devfull   ? "DEV FULL"
         : mb.mapfull ? "MAP FULL"
                      : "");
    const struct mb_device *d = mb.dev + selected;
    switch (page) {
    case HOME: {
        struct uart_fmt f;
        decode_uart_format(&f);
        int c = mb_coverage();
        TEXT(1, "%u %u%c%u %s   CAP %s", mb.baud ? mb.baud : (unsigned)decode_baud(), f.bits, "NOE"[f.parity], f.stop,
             decode_rx() ? (decode_source() == 1 ? "CH1" : "CH2") : "DIFF", c < 0 ? "-" : "");
        if (c >= 0) LINE(1, UI_GREEN, "                           %d.%d%%", c / 10, c % 10);
        TEXT(2, "Frames %-10u Valid %-10u CRC %u", mb.frames, mb.valid, mb.crc);
        TEXT(3, "Devices %u  Exceptions %u  Cut %u", mb.devices, mb.exceptions, mb.cut);
        TEXT(4, "UART %u  Gap %u  Overflow %u", mb.uart, mb.gap, mb.overflow);
        LINE(5, UI_MUTED, " ID    Frames      CRC       EX    Avg us");
        draw_list(6, 5);
        if (!mb.devices && mb.state == MB_WAIT)
            TEXT(7, "Waiting for acquisition - run scope");
        else if (!mb.devices && mb.state == MB_CONFIG)
            TEXT(7, "Setup changed - reset in Options");
        else if (!mb.devices)
            TEXT(7, "Waiting for a valid Modbus RTU frame");
        else if (nth(0) == count())
            TEXT(7, "No address matches filters");
        TEXT(11, "Pairs %u   Short %u   Length %u", mb.pairs, mb.short_frame, mb.length);
        BTN("Detail       Errors       Map          Options");
        break;
    }
    case DEVICE: {
        TEXT(1, "ID %u   Frames %u   Valid %u", d->id, d->frames, d->valid);
        unsigned ratio = d->checked ? (unsigned)(10000ULL * d->crc / d->checked) : 0;
        TEXT(2, "CRC %u / %u (%u.%02u%%)  EX %u", d->crc, d->checked, ratio / 100, ratio % 100, d->exceptions);
        TEXT(3, "First %u ms    Last %u ms", d->first, d->seen);
        TEXT(4, "Requests %u    Responses %u", d->requests, d->replies);
        TEXT(5, "Uncertain %u   Pairs %u", d->uncertain, d->pairs);
        TEXT(6, "FC03 %u   FC04 %u   FC06 %u", d->fc[2], d->fc[3], d->fc[5]);
        TEXT(7, "FC16 %u   FC23 %u", d->fc[7], d->fc[9]);
        if (d->pairs) TEXT(8, "Response us: min %u  avg %u  max %u", d->min, (unsigned)(d->sum / d->pairs), d->max);
        TEXT(10, "Right: all functions and exception counts");
        BTN("Frames       Errors       Map          Timing");
        break;
    }
    case COUNTS:
        TEXT(1, "ID %u    FC (decimal)      Exception (hex)", d->id);
        for (unsigned i = 0; i < 10; i++)
            TEXT(i + 2, "%3u %10u           %s %10u", mb_codes[i], d->fc[i],
                 ((const char *[]){"01", "02", "03", "04", "05", "06", "08", "0A", "0B", "Other"})[i], d->ex[i]);
        LINE(12, UI_ACCENT, "Other FC %u   Back", d->fc[10]);
        break;
    case TIMING:
        TEXT(1, "ID %u   Pairs %u   Unpaired %u", d->id, d->pairs, d->valid - 2 * d->pairs);
        if (d->pairs) {
            TEXT(2, "Min %u   Avg %u us", d->min, (unsigned)(d->sum / d->pairs));
            TEXT(3, "Max %u   Last %u us", d->max, d->last);
        } else
            TEXT(2, "Response time unavailable");
        for (unsigned i = 0; i < 6; i++) {
            static const char *const bin[] = {"<5", "5-10", "10-20", "20-50", "50-100", ">=100"};
            TEXT(i + 5, "%6s ms    %9u", bin[i], d->hist[i]);
            if (d->pairs) gfx_fill(160, 97 + 18 * i, (int)(145ULL * d->hist[i] / d->pairs), 6, UI_CH2);
        }
        BTN("Back");
        break;
    case MAP:
        TEXT(1, "%s   %s   %s", mb_opt.input ? "Input" : "Holding", formats[mb_opt.format],
             mb_opt.changed ? "Changed only" : "All");
        TEXT(2, " ID   Addr   Value   Changes Src");
        draw_list(3, 9);
        if (nth(0) == count()) TEXT(5, "No matching registers");
        BTN("Details      Format       Changed      Type");
        break;
    case REG: {
        const struct mb_reg *r = mb.reg + reg_index;
        TEXT(1, "ID %u  %s  Offset %u", r->id, r->input ? "Input" : "Holding", r->offset);
        if (r->reads) {
            TEXT(2, "UINT %u   INT %d   HEX %04X", r->value, (int16_t)r->value, r->value);
            char bits[17] = {0};
            for (unsigned i = 0; i < 16; i++)
                bits[i] = '0' + ((r->value >> (15 - i)) & 1);
            TEXT(3, "BIN %s", bits);
            TEXT(4, "Previous %u   Min %u   Max %u", r->prev, r->min, r->max);
            TEXT(5, "Reads %u   Changes %u", r->reads, r->changes);
            TEXT(6, "Read at %u ms", (unsigned)(r->time / 1000));
            if (r->changes) TEXT(7, "Last change at %u ms", r->changed);
            if (r->baseline) TEXT(8, "Baseline %u   Delta %d", r->base, (int)r->value - r->base);
        } else
            TEXT(2, "No verified read");
        if (r->offset < 9999) TEXT(10, "Reference %u", r->offset + (r->input ? 30001 : 40001));
        if (r->write_source) TEXT(9, "Write %u   Status %c", r->write, r->write_source);
        BTN("Back");
        break;
    }
    case ERRORS:
    case FRAMES:
        TEXT(1, "Time ms    ID  FC   Event     Data   %s", frozen ? "Frozen" : "");
        draw_list(2, 9);
        BTN(page == ERRORS ? "Details      Filter       Freeze       Clear" : "Details      Filter       Freeze");
        break;
    case EVENT: {
        const struct mb_event *e = &detail;
        TEXT(1, "%u ms   %s  Flags %03X", e->ms, reason(e->flags), e->flags);
        TEXT(2, "ID %u%s   FC %02X   Length %u", e->data[0], e->flags & ~(MB_EXCEPTION | MB_UNKNOWN) ? "?" : "",
             e->data[1], e->len);
        if (!(e->flags & (MB_SHORT | MB_CUT | MB_OVERFLOW)))
            TEXT(3, "CRC received %04X  calculated %04X", e->got, e->calc);
        if (e->flags & MB_EXCEPTION) TEXT(4, "%02X %s", e->data[2], mb_exception(e->data[2]));
        if (e->qty) TEXT(5, "Offset %u   Quantity %u", e->offset, e->qty);
        for (unsigned i = 0; i < 8 && i < e->len; i++) {
            char b[3];
            b[log_format(b, 2, "%02X", e->data[i])] = 0;
            gfx_text(5 + i * 30, 120, b, &font_medium, UI_CH2);
        }
        BTN("Back");
        break;
    }
    case OPTIONS:
        gfx_fill(2, 19 + 18 * row, 316, 16, UI_SELECT);
        TEXT(1, "Device filter       %u (0 = All)", mb_opt.id);
        TEXT(2, "Function (decimal)  %u (0 = All)", mb_opt.fc);
        TEXT(3, "Register type       %s", mb_opt.input ? "Input" : "Holding");
        TEXT(4, "Format              %s", formats[mb_opt.format]);
        TEXT(5, "Address             %s", mb_opt.reference ? "Reference" : "Offset");
        TEXT(6, "Changed only        %s", mb_opt.changed ? "On" : "Off");
        TEXT(7, "Set baseline");
        TEXT(8, "Reset / start session");
        TEXT(9, "Stop session");
        TEXT(10, "Capture quality");
        TEXT(11, "Return to scope");
        BTN("Select       Left/Right to adjust");
        break;
    case COVERAGE:
        TEXT(1, "Active %u ms    Observed %u ms", (unsigned)(mb.active / 1000), (unsigned)(mb.observed / 1000));
        TEXT(2, "Unobserved %u ms", (unsigned)((mb.active - mb.observed) / 1000));
        TEXT(3, "Records %u    Gaps %u", mb.captures, mb.gaps);
        TEXT(4, "Longest gap %u ms", (unsigned)(mb.longest / 1000));
        TEXT(5, "Cut %u   Discarded bytes %u", mb.cut, mb.lost);
        TEXT(6, "Overflow %u", mb.overflow);
        TEXT(7, "Device skips %u    Map skips %u", mb.devfull, mb.mapfull);
        TEXT(8, "CRC checks %u   Mismatch %u", mb.checked, mb.crc);
        TEXT(10, "No pairing across acquisition gaps");
        BTN("Back");
        break;
    case CONFIRM:
        TEXT(4, "%s", option == 7 ? "Reset and start a new session?" : "Clear error history?");
        BTN("Confirm      Back to cancel");
        break;
    }
}
