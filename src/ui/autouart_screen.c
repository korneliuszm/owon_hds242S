#include "autouart_screen.h"
#include "scope_screen.h"
#include <string.h>

static void row(int y, const char *s) {
    gfx_text(12, y, s, &font_fixed_medium, UI_TEXT);
}
static void number(char *b, int n) {
    ui_fmt_fixed(b + strlen(b), n, 0);
}
static void voltage(char *b, const struct au_session *a, int v) {
    ui_fmt_si_short(b + strlen(b), (v - a->offset) * a->volts, "V");
}
void ui_autouart_draw(const struct au_view *v) {
    const struct au_session *a = v->session;
    gfx_fill(0, 0, GFX_W, GFX_H, UI_BLACK);
    gfx_fill(0, 0, GFX_W, 27, UI_PANEL);
    gfx_fill(0, 211, GFX_W, 29, UI_PANEL);
    char b[80] = "AUTO UART    CH";
    number(b, v->source);
    gfx_text(12, 7, b, &font_fixed_medium, UI_ACCENT);
    if (v->busy) gfx_text(212, 7, "Busy", &font_fixed_medium, UI_RED);
    if (!a || a->state == AU_IDLE || a->state == AU_ERROR) {
        if (a && a->state == AU_ERROR) {
            row(40, a->result.reason);
            row(90, "Check signal and sample rate");
            row(110, "Few frames? Lengthen timebase");
            row(130, "Few samples/bit? Shorten timebase");
        } else
            row(95, "Select scan mode");
        row(218, "Quick      Deep            Back: cancel");
        return;
    }
    if (a->state != AU_READY || v->index >= a->result.count) {
        row(98, a->deep ? "Deep Scan ..." : "Quick Scan ...");
        row(218, "Back to cancel");
        return;
    }
    const struct au_result *r = &a->result;
    const struct au_match *m = r->best + v->index;
    const struct uart_trial_stats *s = &m->stats;
    b[0] = 0;
    number(b, v->index + 1);
    strcat(b, "/");
    number(b, r->count);
    gfx_text(265, 7, b, &font_fixed_medium, UI_TEXT);
    char fmt[] = {' ', ' ', '0' + m->fmt.bits, "NOE"[m->fmt.parity], '0' + m->fmt.stop, 0};
    b[0] = 0;
    number(b, m->baud);
    strcat(b, fmt);
    strcat(b, m->inv ? "  INV" : "  NORM");
    if (m->custom) strcat(b, "  CUSTOM");
    gfx_text(12, 34, b, &font_fixed_medium, v->source == 1 ? UI_CH1 : UI_CH2);
    strcpy(b, "Measured ");
    number(b, m->measured);
    strcat(b, "   ");
    float diff = 10000.f * ((float)m->measured / m->baud - 1);
    ui_fmt_fixed(b + strlen(b), (int)(diff + (diff < 0 ? -.5f : .5f)), 2);
    strcat(b, " %");
    row(55, b);
    strcpy(b, a->uncertain ? "~Low " : "Low ");
    voltage(b, a, r->level.low);
    strcat(b, "   High ");
    voltage(b, a, r->level.high);
    row(77, b);
    strcpy(b, "Valid ");
    number(b, s->valid);
    strcat(b, "/");
    number(b, s->full);
    strcat(b, "   Match ");
    number(b, m->score);
    row(98, b);
    if (v->details) {
        strcpy(b, "Bit ");
        ui_fmt_si_short(b + 4, 1.f / m->measured, "s");
        strcat(b, "   ");
        ui_fmt_fixed(b + strlen(b), (int)(10 * r->fs / m->measured + .5f), 1);
        strcat(b, " samples/bit");
        row(120, b);
        strcpy(b, m->inv ? "Idle low   Threshold " : "Idle high  Threshold ");
        voltage(b, a, (r->level.hi + r->level.lo) / 2);
        row(141, b);
        strcpy(b, "Stop err ");
        number(b, s->framing);
        strcat(b, "  Parity ");
        number(b, s->parity);
        strcat(b, "  Cut ");
        number(b, s->cut);
        row(162, b);
    } else {
        const char *hex = "0123456789ABCDEF";
        char ascii[13] = {0};
        unsigned n = s->full < 12 ? s->full : 12;
        for (unsigned i = 0; i < n; i++) {
            unsigned c = s->bytes[i];
            b[i * 3] = hex[c >> 4];
            b[i * 3 + 1] = hex[c & 15];
            b[i * 3 + 2] = ' ';
            ascii[i] = c >= 32 && c < 127 ? c : '.';
        }
        b[3 * n] = 0;
        row(127, b);
        row(150, ascii);
    }
    if (r->multiple) {
        const struct au_match *other = r->best + (v->index ? 0 : 1);
        const char *why = other->baud != m->baud           ? "Competing bit periods"
                          : other->inv != m->inv           ? "Both polarities fit"
                          : other->fmt.stop != m->fmt.stop ? "Idle may be an extra stop bit"
                                                           : "Data may include a parity bit";
        gfx_text(12, 181, v->details ? why : "Multiple matches", &font_fixed_medium, UI_ACCENT);
    }
    if (r->limited) row(196, "Timing sample limited");
    row(218, v->details ? "Apply      Next       Rescan    Preview" : "Apply      Next       Rescan    Details");
}
