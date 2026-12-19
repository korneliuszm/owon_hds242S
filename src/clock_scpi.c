// The clock's commands (clock.h; docs/scpi.md "Clock"): SCPI-99's :SYSTem:DATE, :TIME and :TZONe in local time, and
// :SYSTem:CLOCk:SYNC? for the BLE bridge and host tools (UTC, offset and stamp: the newer setting wins). OpenOSC has none.
#include "clock_scpi.h"

#include "board.h"
#include "clock.h"
#include "scpi.h"

#define ERR_RANGE SCPI_ERR_ILLEGAL_VALUE

// N comma-separated integers, the first ones up to 4294967295 (a UTC time); a sign allowed. False if not exactly N.
static bool numbers(const char *p, long long *v, int n) {
    char tok[16];
    int k = 0;
    while (scpi_param_next(&p, tok, sizeof tok)) {
        if (k == n) return false;
        const char *s = tok;
        bool neg = *s == '-';
        if (*s == '+' || *s == '-') s++;
        if (!*s) return false;
        long long x = 0;
        for (; *s; s++) {
            if (*s < '0' || *s > '9' || x > 9999999999LL) return false;
            x = x * 10 + (*s - '0');
        }
        v[k++] = neg ? -x : x;
    }
    return k == n;
}

static void out_u32(scpi_out_t *out, uint32_t v) {
    char b[11];
    int i = 10;
    b[i] = 0;
    do {
        b[--i] = (char)('0' + v % 10U);
        v /= 10U;
    } while (v);
    scpi_out_str(out, b + i);
}

static void local_now(struct clock_tm *t) {
    uint32_t utc = clock_utc(board_millis());
    clock_civil(clock_local(utc, clock_tz()), t);
}

// A new local date or time of day: UTC from it, the stamp now (a host set it)
static int set_local(const struct clock_tm *t) {
    uint32_t local;
    if (!clock_from_civil(t, &local)) return ERR_RANGE;
    uint32_t utc = (uint32_t)((int64_t)local - (int64_t)clock_tz() * 60);
    return clock_set(utc, clock_tz(), utc, board_millis()) ? SCPI_OK : ERR_RANGE;
}

static int s_date(const scpi_req_t *req) {
    long long v[3];
    if (!numbers(req->params, v, 3)) return SCPI_ERR_MISSING_PARAM;
    if (v[0] < 2026 || v[0] > 2105 || v[1] < 1 || v[1] > 12 || v[2] < 1 || v[2] > 31) return ERR_RANGE;
    struct clock_tm t = {0};
    if (clock_valid()) local_now(&t);  // the time of day kept; else midnight
    t.year = (uint16_t)v[0];
    t.mon = (uint8_t)v[1];
    t.day = (uint8_t)v[2];
    return set_local(&t);
}

static int s_time(const scpi_req_t *req) {
    long long v[3];
    if (!numbers(req->params, v, 3)) return SCPI_ERR_MISSING_PARAM;
    if (v[0] < 0 || v[0] > 23 || v[1] < 0 || v[1] > 59 || v[2] < 0 || v[2] > 59) return ERR_RANGE;
    if (!clock_valid()) return SCPI_ERR_EXEC;  // a time of day needs a date: :SYSTem:DATE first
    struct clock_tm t;
    local_now(&t);
    t.hour = (uint8_t)v[0];
    t.min = (uint8_t)v[1];
    t.sec = (uint8_t)v[2];
    return set_local(&t);
}

// "2026,12,3" and "21,14,5": local; zeros while no time is set
static int q_date_time(const scpi_req_t *req, scpi_out_t *out) {
    struct clock_tm t = {0};
    if (clock_valid()) local_now(&t);
    bool date = req->ctx != NULL;
    scpi_out_int(out, date ? t.year : t.hour);
    scpi_out_str(out, ",");
    scpi_out_int(out, date ? t.mon : t.min);
    scpi_out_str(out, ",");
    scpi_out_int(out, date ? t.day : t.sec);
    return SCPI_OK;
}

// Hours and minutes east of UTC, the minutes with the hours' sign: "-5,0", "5,30", "-3,-30"
static int s_tz(const scpi_req_t *req) {
    long long v[2] = {0, 0};
    if (!numbers(req->params, v, 2) && !numbers(req->params, v, 1)) return SCPI_ERR_MISSING_PARAM;
    if (v[1] < -59 || v[1] > 59 || (v[0] < 0 && v[1] > 0) || (v[0] > 0 && v[1] < 0)) return ERR_RANGE;
    long long m = v[0] * 60 + v[1];
    return m >= -CLOCK_TZ_MAX && m <= CLOCK_TZ_MAX && clock_set_tz((int)m) ? SCPI_OK : ERR_RANGE;
}

static int q_tz(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    scpi_out_int(out, clock_tz() / 60);
    scpi_out_str(out, ",");
    scpi_out_int(out, clock_tz() % 60);
    return SCPI_OK;
}

// :SYSTem:CLOCk:SYNC? [<utc>,<tz minutes>,<stamp>]: kept if its stamp is newer than ours; replies the time now
// ("0,0,0" while none). Stamp 0: the asker has no time.
static int q_sync(const scpi_req_t *req, scpi_out_t *out) {
    uint32_t now = board_millis();
    if (req->params[0]) {
        long long v[3];
        if (!numbers(req->params, v, 3) || v[0] < 0 || v[0] > 0xFFFFFFFFLL || v[2] < 0 || v[2] > 0xFFFFFFFFLL ||
            v[1] < -CLOCK_TZ_MAX || v[1] > CLOCK_TZ_MAX) {
            return ERR_RANGE;
        }
        clock_sync((uint32_t)v[0], (int)v[1], (uint32_t)v[2], now);
    }
    out_u32(out, clock_utc(now));
    scpi_out_str(out, ",");
    scpi_out_int(out, clock_valid() ? clock_tz() : 0);
    scpi_out_str(out, ",");
    out_u32(out, clock_stamp());
    return SCPI_OK;
}

static const scpi_cmd_t cmds[] = {
    {":SYSTem:DATE", s_date, q_date_time, (void *)1},
    {":SYSTem:TIME", s_time, q_date_time, NULL},
    {":SYSTem:TZONe", s_tz, q_tz, NULL},
    {":SYSTem:CLOCk:SYNC", NULL, q_sync, NULL},
};

void clock_scpi_register(void) { SCPI_REGISTER(cmds); }
