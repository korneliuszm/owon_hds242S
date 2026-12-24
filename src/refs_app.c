#include "refs_app.h"

#include <string.h>

#include "deepread.h"
#include "ui/menu_scope.h"
#include "scope.h"
#include "scope_keys.h"
#include "scpi.h"
#include "timebase.h"
#include "vdiv.h"

#define ERR_STATE -221  // not possible in the current state

static uint8_t shown;   // bit n: Rn+1 asked to show
static uint8_t follow;  // bit n: Rn+1 drawn at its channel's V/div and position now
static uint8_t source = 1;

int refs_app_source(void) { return source; }
void refs_app_set_source(int ch) { source = ch == 2 ? 2 : 1; }
bool refs_app_shown(unsigned n) { return n < REF_SLOTS && (shown >> n & 1U); }

void refs_app_show(unsigned n, bool on) {
    if (n < REF_SLOTS) shown = (uint8_t)(on ? shown | 1U << n : shown & ~(1U << n));
}

uint8_t refs_app_mask(void) {
    uint8_t m = 0;
    for (unsigned n = 0; n < REF_SLOTS; n++) {
        if (refs_app_shown(n) && refs_valid(n)) m |= (uint8_t)(1U << n);
    }
    return m;
}

bool refs_app_follows(unsigned n) { return n < REF_SLOTS && (follow >> n & 1U); }

void refs_app_set_follow(unsigned n, bool on) {
    if (n < REF_SLOTS) follow = (uint8_t)(on ? follow | 1U << n : follow & ~(1U << n));
}

// Its V/div on the screen as it was taken, microvolts at the BNC: a fine one where that is valid and `range` its range
static uint32_t ref_uv(const struct ref_info *i) {
    uint32_t uv = vdiv_of_code(i->v_fine);
    return uv && vdiv_range(uv) == i->range ? uv : vdiv_step_uv(i->range);
}

static uint32_t probe_of(const struct ref_info *i) {
    static const uint16_t probe[] = {1, 10, 100, 1000};
    return probe[i->probe & 3U];
}

void refs_app_scale(unsigned n, float *gain, int16_t *from, int16_t *to) {
    struct ref_info i;
    *gain = 1.0f, *from = *to = 0;
    if (!refs_info(n, &i)) return;
    if (!refs_app_follows(n)) {
        if (ref_uv(&i) == vdiv_step_uv(i.range)) return;
        *gain = (float)vdiv_step_uv(i.range) / (float)ref_uv(&i);  // magnified as it was on the screen
        *from = *to = i.pos;
        return;
    }
    struct scope_channel c;
    scope_channel(i.ch, &c);
    *gain = (float)vdiv_step_uv(i.range) * (float)probe_of(&i) / (float)sk_tip_uv(&c);
    *from = i.pos, *to = c.pos;
}

uint16_t refs_app_state(void) { return (uint16_t)(shown | follow << 4 | (source == 2 ? 0x100U : 0U)); }

void refs_app_restore(uint16_t v) {
    shown = v & 0x0FU;
    follow = v >> 4 & 0x0FU;
    source = v & 0x100U ? 2 : 1;
}

// The timebase a reference was taken at: its fine one where that is valid and `timebase` its nearest step
static unsigned ref_timebase(const struct ref_info *i) {
    unsigned f = i->tb_fine;
    return timebase_is_fine(f) && timebase_valid(f) && timebase_nearest(f) == i->timebase ? f : i->timebase;
}

enum ref_result refs_app_save(unsigned n, int ch) {
    struct scope_channel c;
    scope_channel(ch, &c);
    if (n >= REF_SLOTS || !c.on) return REF_FAILED;
    struct scope_info si;
    scope_info(&si);
    int8_t *pts = deep_buffer();
    if (scope_read_screen(ch, pts, REF_POINTS) != (int)REF_POINTS) return REF_FAILED;
    struct ref_info i = {0, (uint8_t)ch, c.rec_range, (uint8_t)sk_probe_idx(&c), (uint8_t)timebase_nearest(si.timebase),
                         c.rec_pos, scope_hoff(), (uint16_t)(timebase_is_fine(si.timebase) ? si.timebase : 0U),
                         (uint16_t)(c.rec_uv == vdiv_step_uv(c.rec_range) ? 0U : vdiv_code(true, c.rec_uv))};
    enum ref_result r = refs_save(n, &i, pts);
    if (r == REF_OK) refs_app_show(n, true);
    return r;
}

enum ref_result refs_app_clear(unsigned n) {
    enum ref_result r = refs_clear(n);
    if (r == REF_OK) refs_app_show(n, false);
    return r;
}

static void cat(char *buf, const char *s) {
    size_t n = strlen(buf);
    while (*s && n < 31U) buf[n++] = *s++;
    buf[n] = 0;
}

void refs_app_text(char *buf, unsigned n, enum ref_result r, bool saved) {
    struct ref_info i;
    char tag[3] = {'R', (char)('1' + (n & 3U)), 0}, ch[5] = {' ', 'C', 'H', '1', 0};
    buf[0] = 0;
    if (r == REF_OK && saved && refs_info(n, &i)) {
        ch[3] = (char)('0' + i.ch);
        cat(buf, "Saved ");
        cat(buf, tag);
        cat(buf, ":");
        cat(buf, ch);
        cat(buf, " ");
        uint32_t uv = ref_uv(&i);
        bool step = uv == vdiv_step_uv(i.range);
        cat(buf, step ? ui_vdiv_names[i.range + 3U * (i.probe & 3U)] : vdiv_name((uint64_t)uv * probe_of(&i)));
        cat(buf, " ");
        cat(buf, sk_timebase_name(ref_timebase(&i)));
        return;
    }
    cat(buf, tag);
    cat(buf, r == REF_OK ? " cleared" : r == REF_BUSY ? ": busy, try again" : r == REF_NO_CHIP ? ": no data flash" : ": failed");
}

// ---- the gateware's slots ----

// Each slot is loaded when its reference, points or scale change; REF_SHOW written when the slots shown do
#define GW_SLOTS 2U                 // the most scope_ref_slots gives (our gateware's)
struct slot_ref {
    uint8_t held;  // the reference in it, plus 1; 0 none
    uint32_t sig;
    float gain;
    int16_t from, to, tag;
};
static struct slot_ref slot_ref[GW_SLOTS];
static int16_t slots_shown = -1;  // REF_SHOW as written; -1 not known (a mode entry, a boot)
static struct {
    unsigned slot;
    int x;  // the next screen column to write
} load;

#define REF_X_FIRST (UI_GRID_X + 1)  // the grid's inside, where the MCU's references draw
#define REF_X_LAST (UI_GRID_X + UI_GRID_W - 2)

static void load_column(void *user, int c, int y0, int y1) {
    (void)user;
    int x = UI_TRACE_X0 + c;
    for (; load.x < x && load.x <= REF_X_LAST; load.x++) scope_ref_column(load.slot, load.x, 1, 0);  // not drawn
    if (x <= REF_X_LAST) scope_ref_column(load.slot, x, y0, y1);
    load.x = x + 1;
}

// With the gateware's layer off (a Single armed) the MCU draws them all, the slots hidden but kept: when the layer
// returns before the next fill, no stale slot shows and the frame still has every line
void refs_app_layer(ui_scope_view_t *v) {
    unsigned slots = scope_ref_slots(), s = 0, mask = 0, layer = scope_trace_layer() ? slots : 0U;
    if (layer > GW_SLOTS) layer = GW_SLOTS;
    for (unsigned n = 0; n < UI_SCOPE_REFS && s < layer; n++) {
        if (!(v->refs >> n & 1U)) continue;
        struct slot_ref *r = &slot_ref[s];
        if (r->held != n + 1U || r->sig != v->ref_sig || r->gain != v->ref_gain[n] || r->from != v->ref_from[n] ||
            r->to != v->ref_to[n]) {
            int mid;
            r->held = 0;
            load.slot = s;
            load.x = REF_X_FIRST;
            bool ok = ui_scope_ref_line(v, n, load_column, NULL, &mid);
            for (; load.x <= REF_X_LAST; load.x++) scope_ref_column(s, load.x, 1, 0);
            if (ok) {
                r->held = (uint8_t)(n + 1U), r->sig = v->ref_sig, r->gain = v->ref_gain[n];
                r->from = v->ref_from[n], r->to = v->ref_to[n], r->tag = (int16_t)mid;
            }
        }
        if (r->held == n + 1U) {  // else the MCU tries (its points can't be read now: an erase runs)
            v->ref_below |= (uint8_t)(1U << n);
            v->ref_tag_y[n] = r->tag;
            mask |= 1U << s;
        }
        s++;
    }
    if (slots && (int16_t)mask != slots_shown) {
        scope_ref_show(mask);
        slots_shown = (int16_t)mask;
    }
}

void refs_app_layer_forget(void) {
    for (unsigned s = 0; s < GW_SLOTS; s++) slot_ref[s].held = 0;
    slots_shown = -1;
}

// --- :REFerence ---------------------------------------------------------------------------------------------

static int slot_of(const scpi_req_t *req) {
    int n = req->nsuffix ? req->suffix[0] : 1;
    return n >= 1 && n <= (int)REF_SLOTS ? n - 1 : -1;
}

static int err_of(enum ref_result r) { return r == REF_OK ? SCPI_OK : r == REF_FAILED ? SCPI_ERR_EXEC : ERR_STATE; }

static int s_source(const scpi_req_t *req) {
    static const char *const choices[] = {"CHANnel1", "CHANnel2", NULL};
    int c = scpi_param_choice(req->params, choices);
    if (c < 0) return req->params[0] ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    refs_app_set_source(c + 1);
    return SCPI_OK;
}

static int q_source(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_str(out, source == 2 ? "CHAN2" : "CHAN1");
    return SCPI_OK;
}

// :REFerence<n>:SAVE [CHANnel1|CHANnel2]: the channel's screen as it is now (the source when none is given)
static int s_save(const scpi_req_t *req) {
    static const char *const choices[] = {"CHANnel1", "CHANnel2", NULL};
    int n = slot_of(req), ch = source;
    if (n < 0) return SCPI_ERR_ILLEGAL_VALUE;
    if (req->params[0]) {
        int c = scpi_param_choice(req->params, choices);
        if (c < 0) return SCPI_ERR_ILLEGAL_VALUE;
        ch = c + 1;
    }
    struct scope_channel c;
    scope_channel(ch, &c);
    if (!c.on) return ERR_STATE;
    return err_of(refs_app_save((unsigned)n, ch));
}

static int s_clear(const scpi_req_t *req) {
    int n = slot_of(req);
    return n < 0 ? SCPI_ERR_ILLEGAL_VALUE : err_of(refs_app_clear((unsigned)n));
}

static int s_disp(const scpi_req_t *req) {
    int n = slot_of(req);
    bool on;
    if (n < 0) return SCPI_ERR_ILLEGAL_VALUE;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_bool(req->params, &on)) return SCPI_ERR_DATA_TYPE;
    if (on && !refs_valid((unsigned)n)) return ERR_STATE;  // nothing saved there
    refs_app_show((unsigned)n, on);
    return SCPI_OK;
}

static int q_disp(const scpi_req_t *req, scpi_out_t *out) {
    int n = slot_of(req);
    if (n < 0) return SCPI_ERR_ILLEGAL_VALUE;
    scpi_out_int(out, (refs_app_mask() >> n) & 1);
    return SCPI_OK;
}

// The points as :DEBug:WAVe:SCReen<n>? gives them: 300 (max, min) pairs of int8 counts, 25 a division
static int q_data(const scpi_req_t *req, scpi_out_t *out) {
    int n = slot_of(req);
    if (n < 0) return SCPI_ERR_ILLEGAL_VALUE;
    int8_t *pts = deep_buffer();
    if (!refs_valid((unsigned)n)) return ERR_STATE;
    if (!refs_read((unsigned)n, 0, pts, REF_POINTS)) return SCPI_ERR_EXEC;  // an erase runs: try again
    scpi_out_block(out, pts, REF_POINTS);
    return SCPI_OK;
}

// "CHAN1,<V/div at the tip>,<s/div>,<position, div>,<horizontal position, div>", or "NONE". The V/div is the range's,
// 25 of DATA?'s counts, also for one taken at a fine V/div
static int q_setup(const scpi_req_t *req, scpi_out_t *out) {
    int n = slot_of(req);
    if (n < 0) return SCPI_ERR_ILLEGAL_VALUE;
    struct ref_info i;
    if (!refs_info((unsigned)n, &i)) {
        scpi_out_str(out, "NONE");
        return SCPI_OK;
    }
    scpi_out_str(out, i.ch == 2 ? "CHAN2," : "CHAN1,");
    scpi_out_sci(out, (double)((float)scope_range_mv(i.range) * 1e-3f * (float)probe_of(&i)), 3);
    scpi_out_str(out, ",");
    scpi_out_sci(out, (double)((float)scope_timebase_ns(ref_timebase(&i)) * 1e-9f), 3);
    scpi_out_str(out, ",");
    scpi_out_sci(out, (double)((float)i.pos / 25.0f), 3);
    scpi_out_str(out, ",");
    scpi_out_sci(out, (double)((float)i.hoff / 25.0f), 3);
    return SCPI_OK;
}

static int s_follow(const scpi_req_t *req) {
    int n = slot_of(req);
    bool on;
    if (n < 0) return SCPI_ERR_ILLEGAL_VALUE;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_bool(req->params, &on)) return SCPI_ERR_DATA_TYPE;
    refs_app_set_follow((unsigned)n, on);
    return SCPI_OK;
}

static int q_follow(const scpi_req_t *req, scpi_out_t *out) {
    int n = slot_of(req);
    if (n < 0) return SCPI_ERR_ILLEGAL_VALUE;
    scpi_out_int(out, refs_app_follows((unsigned)n));
    return SCPI_OK;
}

// "<signature>,<held>,<shown>,<follow>": the signature changes with every save or clear; the rest are masks, bit n Rn+1.
// One query for a host that keeps copies: it re-reads DATA? and SETup? only when the signature moves.
static int q_state(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    unsigned held = 0;
    for (unsigned n = 0; n < REF_SLOTS; n++) held |= refs_valid(n) ? 1U << n : 0U;
    scpi_out_int(out, (long)(refs_signature() & 0x7FFFFFFFU));
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)held);
    scpi_out_str(out, ",");
    scpi_out_int(out, refs_app_mask());
    scpi_out_str(out, ",");
    scpi_out_int(out, follow);
    return SCPI_OK;
}

static const scpi_cmd_t cmds[] = {
    {":REFerence:SOURce", s_source, q_source, NULL},
    {":REFerence:STATe", NULL, q_state, NULL},
    {":REFerence#:SAVE", s_save, NULL, NULL},
    {":REFerence#:CLEar", s_clear, NULL, NULL},
    {":REFerence#:DISPlay", s_disp, q_disp, NULL},
    {":REFerence#:FOLLow", s_follow, q_follow, NULL},
    {":REFerence#:DATA", NULL, q_data, NULL},
    {":REFerence#:SETup", NULL, q_setup, NULL},
};

void refs_scpi_register(void) { SCPI_REGISTER(cmds); }
