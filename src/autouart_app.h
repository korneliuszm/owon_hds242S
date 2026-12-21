#ifndef AUTOUART_APP_H
#define AUTOUART_APP_H
#include "autouart.h"
#include "scpi.h"
enum au_state { AU_IDLE, AU_ACQUIRE, AU_SCAN, AU_READY, AU_ERROR };
struct au_session {
    enum au_state state;
    unsigned id, ch, records;
    bool deep, uncertain;
    float volts, offset;
    struct au_result result;
};
const struct au_session *au_status(void);
bool au_start(bool deep);
void au_cancel(void);
void au_invalidate(void);
bool au_apply(unsigned id, unsigned index);
void au_poll(uint32_t now);
bool au_active(void);
unsigned au_source(void);
void decode_apply_uart(unsigned ch, const struct au_match *m);
int8_t *au_second_record(void);
int au_scpi_set(const scpi_req_t *req);
int au_scpi_query(const scpi_req_t *req, scpi_out_t *out);
#endif
