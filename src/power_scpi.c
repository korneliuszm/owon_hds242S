// OpenOSC's idle settings over SCPI, on powermgr's own choices: SYST:POW:TIM in minutes (0 off, 10, 30, 60), SYST:DISP:TIM in
// seconds before the screen dims (0 off, 30, 60, 300, 600, 1800; keys only restart it), SYST:DISP:DIM the dimmed level in percent
// of full duty (fixed here: only its value is accepted). A value that is not a choice: -222, as OpenOSC.
#include "power_scpi.h"

#include <string.h>

#include "powermgr.h"
#include "scpi.h"
#include "ui/menu_scope.h"
#include "wake.h"

#define ERR_RANGE -222
#define DIM_PCT ((long)(PM_DIM_DUTY / 10U))  // the dimmed duty of 1000, in percent

static const long off_min[PM_OFF_CHOICES] = {0, 10, 30, 60};
static const long dim_s[PM_DIM_CHOICES] = {0, 30, 60, 300, 600, 1800};

static int index_of(const long *list, int n, long v) {
    for (int i = 0; i < n; i++) {
        if (list[i] == v) return i;
    }
    return -1;
}

static int s_idle(const scpi_req_t *req) {
    long v;
    if (!req->params[0]) return SCPI_ERR_MISSING_PARAM;
    if (!scpi_param_long(req->params, &v)) return SCPI_ERR_DATA_TYPE;
    if (req->ctx == (void *)0) {
        int i = index_of(off_min, PM_OFF_CHOICES, v);
        if (i < 0) return ERR_RANGE;
        powermgr_set_autooff(i);
    } else if (req->ctx == (void *)1) {
        int i = index_of(dim_s, PM_DIM_CHOICES, v);
        if (i < 0) return ERR_RANGE;
        powermgr_set_dim(i);
    } else if (v != DIM_PCT) {
        return ERR_RANGE;
    }
    return SCPI_OK;
}

static int q_idle(const scpi_req_t *req, scpi_out_t *out) {
    long v = req->ctx == (void *)0 ? off_min[powermgr_autooff()] : req->ctx == (void *)1 ? dim_s[powermgr_dim()]
                                                                                         : DIM_PCT;
    scpi_out_int(out, v);
    return SCPI_OK;
}

// ---- SYST:SET "path",value, SYST:SET? "path", SYST:SET:KEYS? "path"[,start] (OpenOSC #333) ----
// The Settings rows by OpenOSC's settings.json paths, values as JSON (numbers bare, names quoted); only the paths we have a
// setting for, with our own choices (Dim after 300 s, Auto off 10 min); another path -224. Errors as OpenOSC's: a value of
// the wrong kind -104, a number not offered -222, a name not offered -224.

#define ERR_TYPE -104
#define ERR_EXTRA -108
#define ERR_NAME -224

static const long dim_pct[1] = {DIM_PCT};
static const long hold_ms[1] = {PM_HOLD_MS};
static const char *const wake_names[WAKE_CHOICES] = {"off", "dmm", "scope", "both"};  // enum wake_on
static const char *const startup_names[1] = {"off"};  // the output is always off at power-up here
static const char *const false_only[1] = {"false"};    // a Boolean we don't have: false (JSON, unquoted)
static const char *const true_only[1] = {"true"};      // a Boolean that is always so here
static const char *const scheme_names[2] = {"current", "high_contrast"};  // System > Colours
static const char *const view_names[2] = {"annotations", "table"};        // Decode > View (OpenOSC's split: none here)

enum { P_BRIGHT, P_DIM, P_DIM_PCT, P_SWAP, P_OFF, P_WAKE, P_HOLD, P_STARTUP, P_SCHEME, P_DEC_VIEW, P_KEEP_OFFSET, P_REF_OUT, P_COUNT };
static const struct setting_path {
    const char *path;
    const long *nums;           // the numbers offered (NULL with names, or brightness's 10-100)
    const char *const *names;   // the names offered
    uint8_t n;
    bool flag;                  // names are JSON Booleans, unquoted
    uint16_t row;               // a menu row (ui/menu_scope.h) holding the choice's index, through power_scpi_rows; 0 none
} paths[P_COUNT] = {
    [P_BRIGHT] = {"display.brightness", NULL, NULL, 0, false, 0},
    [P_DIM] = {"display.backlight_timeout_s", dim_s, NULL, PM_DIM_CHOICES, false, 0},
    [P_DIM_PCT] = {"display.backlight_idle_percent", dim_pct, NULL, 1, false, 0},
    [P_SWAP] = {"display.swap_channels", NULL, false_only, 1, true, 0},  // zoyi_gui polls it
    [P_OFF] = {"power_off_minutes", off_min, NULL, PM_OFF_CHOICES, false, 0},
    [P_WAKE] = {"power.wake", NULL, wake_names, WAKE_CHOICES, false, 0},
    [P_HOLD] = {"hold_ms", hold_ms, NULL, 1, false, 0},
    [P_STARTUP] = {"generator.startup_output", NULL, startup_names, 1, false, 0},
    [P_SCHEME] = {"scope.appearance.scheme", NULL, scheme_names, 2, false, UI_SYS_SCHEME},
    [P_DEC_VIEW] = {"scope.decoder.view", NULL, view_names, 2, false, UI_DEC_VIEW},
    [P_KEEP_OFFSET] = {"scope.keys.keep_offset", NULL, true_only, 1, true, 0},  // Auto Setup never moves a position
    [P_REF_OUT] = {"generator.reference_output", NULL, true_only, 1, true, 0},  // the probe terminal is always on
};

static int32_t (*row_get)(uint16_t id);
static void (*row_set)(uint16_t id, int32_t v);

void power_scpi_rows(int32_t (*get)(uint16_t id), void (*set)(uint16_t id, int32_t v)) {
    row_get = get;
    row_set = set;
}

static const char *skip_blanks(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

// A quoted path ("" allowed): lower-case letters, digits, '_' and '.'; *p moves past it and the blanks after it
static int parse_path(const char **p, char *out, size_t cap) {
    const char *s = skip_blanks(*p);
    if (!*s) return SCPI_ERR_MISSING_PARAM;
    if (*s != '"' && *s != '\'') return ERR_TYPE;
    char quote = *s++;
    size_t n = 0;
    for (; *s && *s != quote; s++) {
        char c = *s;
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.') || n + 1 >= cap) return ERR_NAME;
        out[n++] = c;
    }
    if (*s != quote) return ERR_TYPE;
    out[n] = 0;
    *p = skip_blanks(s + 1);
    return SCPI_OK;
}

static int find_path(const char *name) {
    for (int i = 0; i < P_COUNT; i++) {
        if (!strcmp(paths[i].path, name)) return i;
    }
    return -1;
}

// The value in force: brightness in percent, else its index in the offered list
static long current(int i) {
    if (paths[i].row) return row_get ? row_get(paths[i].row) % paths[i].n : 0;
    switch (i) {
    case P_BRIGHT: return powermgr_brightness() * 10L;
    case P_DIM: return powermgr_dim();
    case P_OFF: return powermgr_autooff();
    case P_WAKE: return powermgr_wake() % WAKE_CHOICES;
    default: return 0;
    }
}

static void out_item(scpi_out_t *out, const struct setting_path *s, long index) {
    if (s->flag) {
        scpi_out_str(out, s->names[index]);
    } else if (s->names) {
        scpi_out_str(out, "\"");
        scpi_out_str(out, s->names[index]);
        scpi_out_str(out, "\"");
    } else {
        scpi_out_int(out, s->nums[index]);
    }
}

static int set_query(const scpi_req_t *req, scpi_out_t *out) {
    const char *p = req->params;
    char name[48];
    int e = parse_path(&p, name, sizeof name);
    if (e) return e;
    if (*p) return ERR_EXTRA;
    int i = find_path(name);
    if (i < 0) return ERR_NAME;
    if (i == P_BRIGHT) scpi_out_int(out, current(i));
    else out_item(out, &paths[i], current(i));
    return SCPI_OK;
}

// The value after the comma, whole: a quoted name (letters, digits, '_', '-') or a decimal integer
static int s_set(const scpi_req_t *req) {
    const char *p = req->params;
    char name[48], word[24];
    int e = parse_path(&p, name, sizeof name);
    if (e) return e;
    if (*p != ',') return *p ? ERR_TYPE : SCPI_ERR_MISSING_PARAM;
    p = skip_blanks(p + 1);
    if (!*p) return SCPI_ERR_MISSING_PARAM;
    int i = find_path(name);
    if (i < 0) return ERR_NAME;
    const struct setting_path *s = &paths[i];
    bool quoted = *p == '"' || *p == '\'';
    if (quoted != (s->names != NULL && !s->flag)) return ERR_TYPE;
    size_t n = 0;
    long v = 0;
    if (s->flag) {  // true|false|ON|OFF|1|0: only the one value offered
        bool on = false;
        while (p[n] && p[n] != ' ' && p[n] != ',') n++;
        if (n >= sizeof word) return ERR_NAME;
        memcpy(word, p, n);
        word[n] = 0;
        p += n;
        bool t = !strcmp(word, "true"), f = !strcmp(word, "false");
        if (!t && !f && !scpi_param_bool(word, &on)) return ERR_NAME;
        if ((t || (!f && on)) != (s->names == true_only)) return ERR_NAME;
        p = skip_blanks(p);
        return *p ? (*p == ',' ? ERR_EXTRA : ERR_TYPE) : SCPI_OK;
    }
    if (quoted) {
        char quote = *p++;
        for (; *p && *p != quote; p++) {
            char c = *p;
            bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
            if (!plain || n + 1 >= sizeof word) return ERR_NAME;
            word[n++] = c;
        }
        if (*p != quote) return ERR_TYPE;
        word[n] = 0;
        p++;
    } else {
        bool neg = *p == '-';
        if (neg) p++;
        for (; *p >= '0' && *p <= '9'; p++, n++) {
            if (n >= 9) return ERR_RANGE;
            v = v * 10 + (*p - '0');
        }
        if (!n) return ERR_TYPE;
        if (neg) v = -v;
    }
    p = skip_blanks(p);
    if (*p) return *p == ',' ? ERR_EXTRA : ERR_TYPE;
    int k = -1;
    if (quoted) {
        for (int j = 0; j < s->n; j++) {
            if (!strcmp(s->names[j], word)) k = j;
        }
        if (k < 0) return ERR_NAME;
    } else if (i == P_BRIGHT) {
        if (v < 10 || v > 100) return ERR_RANGE;
        powermgr_set_brightness((int)((v + 5) / 10));  // our ten levels: the nearest one (65 % is level 7)
        return SCPI_OK;
    } else {
        k = index_of(s->nums, s->n, v);
        if (k < 0) return ERR_RANGE;
    }
    if (s->row && row_set) row_set(s->row, k);
    else if (i == P_DIM) powermgr_set_dim(k);
    else if (i == P_OFF) powermgr_set_autooff(k);
    else if (i == P_WAKE) powermgr_set_wake(k);
    return SCPI_OK;  // the fixed ones: their one value changes nothing
}

// total,count,items from start: the paths under a group ("" all of them), or a path's offered values
static int keys_query(const scpi_req_t *req, scpi_out_t *out) {
    const char *p = req->params;
    char name[48];
    int e = parse_path(&p, name, sizeof name);
    if (e) return e;
    long start = 0;
    if (*p) {
        if (*p != ',' || !scpi_param_long(skip_blanks(p + 1), &start) || start < 0) return ERR_RANGE;
    }
    char items[400];
    scpi_out_t list = {.buf = items, .cap = sizeof items};
    long total = 0, count = 0;
    int i = find_path(name);
    size_t len = strlen(name);
    for (int j = 0; j < (i >= 0 ? paths[i].n : P_COUNT); j++) {
        if (i < 0 && len && (strncmp(paths[j].path, name, len) || paths[j].path[len] != '.')) continue;
        if (total++ < start) continue;
        if (count++) scpi_out_str(&list, ",");
        if (i >= 0) {
            out_item(&list, &paths[i], j);
        } else {
            scpi_out_str(&list, "\"");
            scpi_out_str(&list, paths[j].path);
            scpi_out_str(&list, "\"");
        }
    }
    if (i < 0 && !total) return ERR_NAME;
    scpi_out_int(out, total);
    scpi_out_str(out, ",");
    scpi_out_int(out, count);
    if (count) {
        scpi_out_str(out, ",");
        scpi_out_bytes(out, items, list.len);
    }
    return SCPI_OK;
}

// A query that fails replies NAN and queues the error, as OpenOSC
static int nan_on_error(int e, scpi_out_t *out) {
    if (!e) return SCPI_OK;
    out->len = 0;
    scpi_out_str(out, "NAN");
    scpi_error_push(e);
    return SCPI_OK;
}

static int q_set(const scpi_req_t *req, scpi_out_t *out) { return nan_on_error(set_query(req, out), out); }
static int q_set_keys(const scpi_req_t *req, scpi_out_t *out) { return nan_on_error(keys_query(req, out), out); }

static const scpi_cmd_t cmds[] = {
    {":SYSTem:POWer:TIMeout", s_idle, q_idle, (void *)0},
    {":SYSTem:DISPlay:TIMeout", s_idle, q_idle, (void *)1},
    {":SYSTem:DISPlay:DIM", s_idle, q_idle, (void *)2},
    {":SYSTem:SET", s_set, q_set, NULL},
    {":SYSTem:SET:KEYS", NULL, q_set_keys, NULL},
};

void power_scpi_register(void) { SCPI_REGISTER(cmds); }
