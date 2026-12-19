#include "refs_app.h"

#include <string.h>

#include "deepread.h"
#include "ui/menu_scope.h"
#include "scope.h"
#include "scope_keys.h"
#include "scpi.h"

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

static float tip_mv(unsigned range, unsigned probe_idx) {
    static const float probe[] = {1, 10, 100, 1000};
    return (float)scope_range_mv((int)range) * probe[probe_idx & 3U];
}

void refs_app_scale(unsigned n, float *gain, int16_t *from, int16_t *to) {
    struct ref_info i;
    *gain = 1.0f, *from = *to = 0;
    if (!refs_app_follows(n) || !refs_info(n, &i)) return;
    struct scope_channel c;
    scope_channel(i.ch, &c);
    *gain = tip_mv(i.range, i.probe) / tip_mv(c.range, (unsigned)sk_probe_idx(&c));
    *from = i.pos, *to = c.pos;
}

uint16_t refs_app_state(void) { return (uint16_t)(shown | follow << 4 | (source == 2 ? 0x100U : 0U)); }

void refs_app_restore(uint16_t v) {
    shown = v & 0x0FU;
    follow = v >> 4 & 0x0FU;
    source = v & 0x100U ? 2 : 1;
}

enum ref_result refs_app_save(unsigned n, int ch) {
    struct scope_channel c;
    scope_channel(ch, &c);
    if (n >= REF_SLOTS || !c.on) return REF_FAILED;
    struct scope_info si;
    scope_info(&si);
    int8_t *pts = deep_buffer();
    if (scope_read_screen(ch, pts, REF_POINTS) != (int)REF_POINTS) return REF_FAILED;
    struct ref_info i = {0, (uint8_t)ch, c.rec_range, (uint8_t)sk_probe_idx(&c), (uint8_t)si.timebase, c.pos, scope_hoff()};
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
        cat(buf, ui_vdiv_names[i.range + 3U * (i.probe & 3U)]);
        cat(buf, " ");
        cat(buf, ui_timebase_names[i.timebase]);
        return;
    }
    cat(buf, tag);
    cat(buf, r == REF_OK ? " cleared" : r == REF_BUSY ? ": busy, try again" : r == REF_NO_CHIP ? ": no data flash" : ": failed");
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

// "CHAN1,<V/div at the tip>,<s/div>,<position, div>,<horizontal position, div>", or "NONE"
static int q_setup(const scpi_req_t *req, scpi_out_t *out) {
    int n = slot_of(req);
    if (n < 0) return SCPI_ERR_ILLEGAL_VALUE;
    struct ref_info i;
    if (!refs_info((unsigned)n, &i)) {
        scpi_out_str(out, "NONE");
        return SCPI_OK;
    }
    static const float probe[] = {1, 10, 100, 1000};
    scpi_out_str(out, i.ch == 2 ? "CHAN2," : "CHAN1,");
    scpi_out_sci(out, (double)((float)scope_range_mv(i.range) * 1e-3f * probe[i.probe & 3U]), 3);
    scpi_out_str(out, ",");
    scpi_out_sci(out, (double)((float)scope_timebase_ns(i.timebase) * 1e-9f), 3);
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
