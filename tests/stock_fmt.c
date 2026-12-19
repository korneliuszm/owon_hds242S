// Stock's rate and trigger-level strings, kept for the tests that compare our tables with stock's (the firmware dropped
// the Owon replies that used them on 2026-11-30).
#include "stock_fmt.h"

#include <stdbool.h>
#include <stdint.h>

void stock_rate(scpi_out_t *out, double sa_s) {
    if (!(sa_s > 0)) sa_s = 0;
    double div = sa_s >= 1e9 ? 1e9 : sa_s >= 1e6 ? 1e6 : sa_s >= 1e3 ? 1e3 : 1.0;
    uint64_t m = (uint64_t)(sa_s / div * 1000.0 + 0.5);  // thousandths of the shown unit
    scpi_out_int(out, (long)(m / 1000U));
    uint32_t rest = (uint32_t)(m % 1000U);
    if (rest) {  // decimals, trailing zeros dropped
        scpi_out_str(out, ".");
        for (uint32_t d = 100U; d && rest; d /= 10U) {
            char c = (char)('0' + rest / d);
            scpi_out_bytes(out, &c, 1);
            rest %= d;
        }
    }
    scpi_out_str(out, div == 1e9 ? "GSa/s" : div == 1e6 ? "MSa/s" : div == 1e3 ? "KSa/s" : "Sa/s");
}

void stock_level(scpi_out_t *out, long long uv) {
    if (uv < 0) {
        scpi_out_str(out, "-");
        uv = -uv;
    }
    bool volts = uv >= 1000000LL;
    long long unit = volts ? 1000000LL : 1000LL;  // microvolts in the unit shown
    unsigned dec = uv < 10 * unit ? 2U : uv < 100 * unit ? 1U : 0U;
    long long step = unit / (dec == 2U ? 100 : dec == 1U ? 10 : 1), n = (uv + step / 2) / step;
    long long per = dec == 2U ? 100 : dec == 1U ? 10 : 1;
    scpi_out_int(out, (long)(n / per));
    if (dec) {
        char frac[4] = {'.', (char)('0' + (n % per) / (per / 10)), dec == 2U ? (char)('0' + n % 10) : 0, 0};
        scpi_out_str(out, frac);
    }
    scpi_out_str(out, volts ? "V" : "mV");
}
