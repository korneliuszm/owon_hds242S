// The bench commands on fpga_bench.c (docs/scpi.md "Debug commands"). Each refuses (-200) unless our gateware runs.
#include "fpga_bench_scpi.h"

#include "fpga.h"
#include "fpga_bench.h"
#include "hot.h"

#define R_ADC_CLOCK 0x50U
#define R_ADC_PHASE 0x53U
#define R_FE_POS1 0x62U

SLOW static int code(enum fpga_bench_r r) {
    return r == FB_OK ? SCPI_OK : r == FB_NOT_OURS ? SCPI_ERR_EXEC : SCPI_ERR_ILLEGAL_VALUE;
}

// Up to n whole numbers, comma separated; how many were there, -1 if one wasn't a number or more followed
SLOW static int numbers(const char *p, long *v, int n) {
    char tok[16];
    int got = 0;
    while (scpi_param_next(&p, tok, sizeof tok)) {
        if (got == n || !scpi_param_long(tok, &v[got])) return -1;
        got++;
    }
    return got;
}

SLOW static void out_list(scpi_out_t *out, const long *v, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        if (i) scpi_out_str(out, ",");
        scpi_out_int(out, v[i]);
    }
}

// :DEBug:FPGA:BUS? <accesses>[,<seed>]: <accesses>,<errors>,<ms>,<first failing or -1>,<register>,<expected>,<read>
// (only the loop, fpga_bench_bus, is hot)
SLOW int fpga_bench_q_bus(const scpi_req_t *req, scpi_out_t *out) {
    long v[2] = {0, 0};
    int n = numbers(req->params, v, 2);
    if (n < 1) return n < 0 ? SCPI_ERR_ILLEGAL_VALUE : SCPI_ERR_MISSING_PARAM;
    if (v[0] < 1 || v[1] < 0) return SCPI_ERR_ILLEGAL_VALUE;
    struct fpga_bus_result r;
    int c = code(fpga_bench_bus((uint32_t)v[0], (uint32_t)v[1], &r));
    if (c != SCPI_OK) return c;
    const long o[] = {(long)r.accesses, (long)r.errors, (long)r.ms, (long)r.first, r.reg, r.want, r.got};
    out_list(out, o, sizeof o / sizeof o[0]);
    return SCPI_OK;
}

// :DEBug:ADC:PHASe <0-63>; ? gives <phase>,<moving>,<held>
SLOW int fpga_bench_s_phase(const scpi_req_t *req) {
    long v;
    if (numbers(req->params, &v, 1) != 1) return SCPI_ERR_MISSING_PARAM;
    return v < 0 ? SCPI_ERR_ILLEGAL_VALUE : code(fpga_bench_phase((unsigned)v));
}

SLOW int fpga_bench_q_phase(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (!fpga_bench_ours()) return SCPI_ERR_EXEC;
    fpga_bench_touch();
    uint16_t r = fpga_read(R_ADC_PHASE);
    const long o[] = {r & 0x3FL, r >> 15, (fpga_bench_held() & FB_HELD_PHASE) != 0};
    out_list(out, o, 3);
    return SCPI_OK;
}

// :DEBug:ADC:EDGE <A>,<B>, each 0 rising or 1 falling; ? gives <A>,<B>,<held>
SLOW int fpga_bench_s_edge(const scpi_req_t *req) {
    long v[2];
    if (numbers(req->params, v, 2) != 2) return SCPI_ERR_MISSING_PARAM;
    return v[0] < 0 || v[1] < 0 ? SCPI_ERR_ILLEGAL_VALUE : code(fpga_bench_edges((unsigned)v[0], (unsigned)v[1]));
}

SLOW int fpga_bench_q_edge(const scpi_req_t *req, scpi_out_t *out) {
    (void)req;
    if (!fpga_bench_ours()) return SCPI_ERR_EXEC;
    fpga_bench_touch();
    uint16_t r = fpga_read(R_ADC_CLOCK);
    const long o[] = {r >> 2 & 1L, r >> 3 & 1L, (fpga_bench_held() & FB_HELD_EDGES) != 0};
    out_list(out, o, 3);
    return SCPI_OK;
}

// :DEBug:ADC:POSition <ch>,<0-30000>; ? <ch> gives <now>,<the scope's>,<held>
SLOW int fpga_bench_s_pos(const scpi_req_t *req) {
    long v[2];
    if (numbers(req->params, v, 2) != 2) return SCPI_ERR_MISSING_PARAM;
    return v[1] < 0 ? SCPI_ERR_ILLEGAL_VALUE : code(fpga_bench_pos((int)v[0], (unsigned)v[1]));
}

SLOW int fpga_bench_q_pos(const scpi_req_t *req, scpi_out_t *out) {
    long ch;
    if (numbers(req->params, &ch, 1) != 1) return SCPI_ERR_MISSING_PARAM;
    if (ch != 1 && ch != 2) return SCPI_ERR_ILLEGAL_VALUE;
    if (!fpga_bench_ours()) return SCPI_ERR_EXEC;
    fpga_bench_touch();
    const long o[] = {fpga_read((uint8_t)(R_FE_POS1 + ch - 1)), (long)fpga_bench_scope_pos((int)ch),
                      (fpga_bench_held() & (ch == 1 ? FB_HELD_POS1 : FB_HELD_POS2)) != 0};
    out_list(out, o, 3);
    return SCPI_OK;
}

// :DEBug:ADC:END: every hold back to the scope's value (also when nothing is held, and under any gateware)
SLOW int fpga_bench_s_end(const scpi_req_t *req) {
    (void)req;
    fpga_bench_end();
    return SCPI_OK;
}
