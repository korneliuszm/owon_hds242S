#include "shots_scpi.h"

#include <string.h>

#include "deepread.h"
#include "hot.h"
#include "scpi.h"
#include "shots.h"
#include "uart_scpi.h"

// Replies are built in the record buffer like DISP:DATA?'s (the meter's trend sits at its end)
#define BLOCK 3840U
_Static_assert(BLOCK + UART_REFILL_AT <= DEEP_REPLY_CAP, "a block plus the unsent rest (USART0's is the larger, USB's is under 64) must fit");
static uint32_t pos, total;  // the next PNG offset to read, and the PNG's length

// 0 when the read fails (the shot reader timed out, review P4): the reply ends short, which the host sees
static size_t read_block(uint8_t *dst) {
    size_t n = total - pos < BLOCK ? total - pos : BLOCK;
    if (!shots_read(pos, dst, n)) {
        pos = total;
        return 0;
    }
    pos += (uint32_t)n;
    return n;
}

static size_t more(const uint8_t *rest, size_t rest_n, const uint8_t **next) {
    if (!next) {  // the reply was dropped
        shots_stream_end();
        return 0;
    }
    if (pos >= total) return rest_n;
    uint8_t *b = (uint8_t *)deep_buffer();
    if (rest_n) memmove(b, rest, rest_n);
    size_t n = read_block(b + rest_n);
    if (pos >= total) shots_stream_end();
    *next = b;
    return rest_n + n;
}

// Shot N's PNG as it is, as an IEEE block, after its CRC-32 is checked against the slot's header
static int send_shot(unsigned n, scpi_out_t *out) {
    if (!shots_stream_begin(n)) return SCPI_ERR_EXEC;
    pos = 0;
    total = shots_stream_len();
    char head[12] = "#9000000000";
    uint32_t t = total;
    for (int i = 10; i >= 2; i--, t /= 10U) head[i] = (char)('0' + t % 10U);
    scpi_out_str(out, head);
    uint8_t *b = (uint8_t *)deep_buffer();
    out->ext = b;
    out->ext_len = read_block(b);
    if (pos < total) out->more = more;
    else shots_stream_end();
    return SCPI_OK;
}

// OpenOSC's MMEM:CAT? and MMEM:DATA? over the shots, named as on the USB drive (SHOTnnnn.PNG, nnnn its sequence
// number): SCREENSHOTS holds them; OpenOSC's other folders exist and are empty; any other name is -257
#define ERR_FILE_NOT_FOUND -256
#define ERR_FILE_NAME -257
#define MMEM_PAGE 10U  // entries a listing page: 10 of about 22 bytes fit the reply buffer
static const char *const folders[] = {"SCREENSHOTS", "LOGS", "CAPTURES", "DECODE", "FRA"};

static int folder_of(const char *name, size_t len) {
    for (unsigned i = 0; i < sizeof folders / sizeof folders[0]; i++)
        if (strlen(folders[i]) == len && strncmp(folders[i], name, len) == 0) return (int)i;
    return -1;
}

static void shot_name(uint32_t seq, char name[13]) {
    memcpy(name, "SHOT0000.PNG", 13);
    for (int i = 7; i >= 4; i--, seq /= 10U) name[i] = (char)('0' + seq % 10U);
}

// MMEM:CAT? "<folder>"[,<start>]: total,count,"name",bytes,... oldest first, at most MMEM_PAGE from START
SLOW static int q_cat(const scpi_req_t *req, scpi_out_t *out) {
    const char *p = req->params;
    char tok[16];
    long start = 0;
    if (!scpi_param_next(&p, tok, sizeof tok)) return SCPI_ERR_MISSING_PARAM;
    int f = folder_of(tok, strlen(tok));
    if (f < 0) return ERR_FILE_NAME;
    if (scpi_param_next(&p, tok, sizeof tok) && (!scpi_param_long(tok, &start) || start < 0)) return SCPI_ERR_DATA_TYPE;
    unsigned total = f == 0 ? shots_count() : 0U;
    unsigned from = (unsigned long)start < total ? (unsigned)start : total;
    unsigned count = total - from < MMEM_PAGE ? total - from : MMEM_PAGE;
    scpi_out_int(out, (long)total);
    scpi_out_str(out, ",");
    scpi_out_int(out, (long)count);
    for (unsigned k = from + 1; k <= from + count; k++) {
        struct shot_info i = {0};
        char name[13];
        shots_info(k, &i);
        shot_name(i.seq % 10000U, name);
        scpi_out_str(out, ",\"");
        scpi_out_str(out, name);
        scpi_out_str(out, "\",");
        scpi_out_int(out, (long)i.bytes);
    }
    return out->overflow ? SCPI_ERR_TOO_MUCH_DATA : SCPI_OK;
}

// MMEM:DATA? "<folder>/<name>": the file as an IEEE block. The newest shot of that number when the numbers wrapped
static int q_mmem_data(const scpi_req_t *req, scpi_out_t *out) {
    const char *p = req->params;
    char tok[40];
    if (!scpi_param_next(&p, tok, sizeof tok)) return SCPI_ERR_MISSING_PARAM;
    const char *slash = strchr(tok, '/');
    int f = slash ? folder_of(tok, (size_t)(slash - tok)) : -1;
    if (f < 0) return ERR_FILE_NAME;
    for (unsigned k = shots_count(); f == 0 && k >= 1; k--) {  // only SCREENSHOTS holds files
        struct shot_info i;
        char name[13];
        if (!shots_info(k, &i)) continue;
        shot_name(i.seq % 10000U, name);
        if (strcmp(name, slash + 1) == 0) return send_shot(k, out);
    }
    return ERR_FILE_NOT_FOUND;
}

static int s_clear(const scpi_req_t *req) {
    (void)req;
    return shots_clear() ? SCPI_OK : SCPI_ERR_EXEC;
}

static int q_status(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    char text[SHOTS_STATUS_MIN];
    shots_status(text, sizeof text);
    scpi_out_str(out, text);
    return SCPI_OK;
}

static const scpi_cmd_t cmds[] = {
    {":SAVe:SHOT:CLEar", s_clear, NULL, NULL},
    {":SAVe:SHOT:STATus", NULL, q_status, NULL},
    {":MMEMory:CATalog", NULL, q_cat, NULL},
    {":MMEMory:DATA", NULL, q_mmem_data, NULL},
};

void shots_scpi_register(void) { SCPI_REGISTER(cmds); }
