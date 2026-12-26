// bench/i2c-source/: what each script says it sends, read back from its pattern by the scope's own I2C decoder at every
// speed, the times between the edges, and the commands.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../bench/i2c-source/command.h"
#include "decode/decode.h"

static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static const uint32_t speeds[] = {10000, 100000, 400000, 1000000, 3400000};
#define SPEEDS (sizeof speeds / sizeof speeds[0])

static struct source src;
static char reply[SRC_REPLY];
static unsigned started, left;

static void hw_start(struct source *s) {
    (void)s;
    started++;
}
static unsigned hw_lines(void) { return 3; }
static void hw_leave(void) { left++; }
static const struct src_hw hw = {.pins = "SCL=GP12 SDA=GP13", .start = hw_start, .lines = hw_lines, .leave = hw_leave};

static const char *tell(const char *fmt, ...) {
    char line[SRC_LINE];
    va_list a;
    va_start(a, fmt);
    vsnprintf(line, sizeof line, fmt, a);
    va_end(a);
    src_command(&src, &hw, line, reply, sizeof reply);
    return reply;
}

// --- the lines as the scope would sample them ---

#define N 65000U
static uint8_t sda_bits[N / 8 + 1], scl_bits[N / 8 + 1];
static struct dec_item items[200];

static unsigned levels(uint32_t word) {
    unsigned v = word & 3U;
    if (src.cfg.open_drain) v ^= 3U;
    if (src.cfg.swap) v = v >> 1 | (v & 1U) << 1;
    return v;
}

// Steps as samples every `each` clocks; steps of a spike's length left out (as the trigger's filter does) or kept
static uint32_t sample(uint32_t each, bool spikes) {
    uint64_t at = 0, next = 0;
    uint32_t n = 0;
    unsigned before = 3;
    memset(sda_bits, 0, sizeof sda_bits);
    memset(scl_bits, 0, sizeof scl_bits);
    for (unsigned i = 0; i < src.words; i++) {
        unsigned v = levels(src.word[i]);
        if (!spikes && pat_clocks(src.word[i]) == PAT_SPIKE_CLOCKS) v = before;
        before = v;
        at += pat_clocks(src.word[i]);
        for (; next < at && n < N; next += each, n++) {
            sda_bits[n >> 3] |= (uint8_t)((v >> 1 & 1U) << (n & 7));
            scl_bits[n >> 3] |= (uint8_t)((v & 1U) << (n & 7));
        }
    }
    CHECK(n < N);
    return n;
}

// The decoder's items as docs/scpi.md DEC:DATA? writes them
static const char *decoded(bool spikes) {
    static char text[2 * PAT_TEXT];
    uint64_t clocks = 0;
    uint32_t each = pat_bit_clocks(src.cfg.speed) / 30;
    for (unsigned i = 0; i < src.words; i++) clocks += pat_clocks(src.word[i]);
    if (clocks / each >= N) each = (uint32_t)(clocks / (N - 1)) + 1;
    uint32_t n = sample(each, spikes);
    struct dig sda = {sda_bits, n}, scl = {scl_bits, n};
    struct dec_result r = {items, 200, 0, false, 0, 0, 0, 0};
    i2c_decode(&sda, &scl, &r);
    size_t at = 0;
    text[0] = 0;
    for (unsigned i = 0; i < r.n && at < sizeof text - 16; i++) {
        unsigned f = r.item[i].flags, v = r.item[i].value;
        at += (size_t)snprintf(text + at, sizeof text - at, "%s%s%02X%s%s%s", i ? " " : "", f & DEC_F_START ? "S" : "",
                               f & DEC_F_ADDR ? v >> 1 : v, !(f & DEC_F_ADDR) ? "" : f & DEC_F_READ ? "R" : "W",
                               f & DEC_F_FRAMING ? "!" : f & DEC_F_ACK ? "+" : "-", f & DEC_F_STOP ? "P" : "");
    }
    return text;
}

static const char *said(void) {
    static char text[PAT_TEXT];
    pat_text(&src.script, src.count, text, sizeof text);
    return text;
}

static void test_scripts(void) {
    static const struct {
        const char *cmd, *text;
    } want[] = {
        {"script write", "S50W+ 12+ 34+ 56+P"},
        {"script write 1", "S50W+ 10+P"},
        {"script read", "S50R+ 20+ 21+ 22-P"},
        {"script read 2", "S50R+ 20+ 21-P"},
        {"script ack", "S50W+P"},
        {"script nack", "S51W-P"},
        {"script restart", "S50W+ 10+ S50R+ 21+ 22-P"},
        {"script ten", "S7AW+ A5+ 5A+P"},
        {"script count", "S50W+ 00+P"},
        {"script stretch", "S50W+ 12+ 34+P"},
        {"script spike", "S50W+ 12+ 34+ 56+P"},
        {"script split", "S50W+ 12+P S50W+ 34+P"},
        {"send S00W- FF- 00+ S7FR- 80- P", "S00W- FF- 00+ S7FR- 80-P"},
        {"send S 50 W+", NULL},
    };
    for (unsigned k = 0; k < SPEEDS * 4; k++) {
        bool od = k & 1U && speeds[k / 4] <= PAT_SPEED_OD_MAX;
        src_init(&src);
        CHECK(!strcmp(tell("speed %lu", (unsigned long)speeds[k / 4]), "ok"));
        if (od) CHECK(!strcmp(tell("mode opendrain"), "ok"));
        if (k & 2U) CHECK(!strcmp(tell("swap on"), "ok"));
        for (unsigned i = 0; i < sizeof want / sizeof want[0]; i++) {
            if (!want[i].text) {
                CHECK(!strncmp(tell("%s", want[i].cmd), "error ", 6));
                continue;
            }
            CHECK(!strcmp(tell("%s", want[i].cmd), "ok"));
            CHECK(!strcmp(said(), want[i].text));
            const char *got = decoded(false);
            CHECK(!strcmp(got, want[i].text));
            if (strcmp(got, want[i].text) != 0) printf("  %s at %lu: %s\n", want[i].cmd, (unsigned long)speeds[k / 4], got);
            // Both lines rest high at the end, for the pause at least
            uint32_t last = src.word[src.words - 1];
            CHECK(levels(last) == 3 && pat_clocks(last) >= 102000U);
        }
        // 32 bytes are the most a number asks for
        CHECK(!strcmp(tell("script write 32"), "ok") && !strcmp(decoded(false), said()));
    }
}

// A cut byte: the decoder shows the bits it saw (the STOP's own clock among them) as an error
static void test_cut(void) {
    src_init(&src);
    tell("script cut");
    CHECK(!strcmp(said(), "S50W+ 12/4P S50W+ 34+P"));
    CHECK(!strcmp(decoded(false), "S50W+ 10!P S50W+ 34+P"));
}

// The spikes are there, 29.4 ns, and without the filter the decoder is misled by them
static void test_spike(void) {
    for (unsigned k = 0; k < SPEEDS; k++) {
        src_init(&src);
        tell("speed %lu", (unsigned long)speeds[k]);
        tell("script spike");
        unsigned spikes = 0, d = 0, c = 0;
        for (unsigned i = 1; i + 1 < src.words; i++) {
            if (pat_clocks(src.word[i]) != PAT_SPIKE_CLOCKS) continue;
            unsigned a = levels(src.word[i - 1]), v = levels(src.word[i]), b = levels(src.word[i + 1]);
            spikes++;
            CHECK(a == b);
            d += (a ^ v) == PAT_SDA && a & PAT_SCL;    // SDA's while SCL is high
            c += (a ^ v) == PAT_SCL && !(a & PAT_SCL);  // SCL's while it is low
            CHECK(pat_clocks(src.word[i - 1]) >= 3 && pat_clocks(src.word[i + 1]) >= 3);
        }
        CHECK(spikes == 2 && d == 1 && c == 1);
        if (speeds[k] >= 1000000) CHECK(strcmp(decoded(true), said()) != 0);
    }
}

// The times between edges, in ns, against the standard's limits as remembered (pattern.c), and the bit's exact length
static void test_times(void) {
    static const struct {
        uint32_t low, high, start, setup, bit;  // ns; bit in clocks
    } least[SPEEDS] = {{4700, 4000, 4700, 250, 10200}, {4700, 4000, 4700, 250, 1020}, {1300, 600, 600, 100, 255},
                       {500, 260, 260, 50, 102}, {160, 60, 160, 10, 30}};
    for (unsigned k = 0; k < SPEEDS; k++) {
        src_init(&src);
        tell("speed %lu", (unsigned long)speeds[k]);
        tell("script restart");
        CHECK(PAT_CLK_HZ / least[k].bit == speeds[k] && PAT_CLK_HZ % least[k].bit == 0);
        uint64_t now = 0, fall = 0, rise = 0, sda_at = 0, rises[60];
        unsigned was = 3, n = 0;
        for (unsigned i = 0; i < src.words; i++) {
            unsigned v = levels(src.word[i]);
            uint64_t ns = now * 1000 / (PAT_CLK_HZ / 1000000U);
            CHECK((was ^ v) != 3);  // never both at once
            if ((was ^ v) == PAT_SCL && v & PAT_SCL) {
                if (fall) CHECK(ns - fall >= least[k].low);
                CHECK(ns - sda_at >= least[k].setup);
                rise = ns;
                rises[n++] = now;
            } else if ((was ^ v) == PAT_SCL) {
                if (rise) CHECK(ns - rise >= least[k].high);
                if (sda_at > rise) CHECK(ns - sda_at >= (least[k].start < 4700 ? least[k].start : 4000));  // START's hold
                fall = ns;
            } else if ((was ^ v) == PAT_SDA) {
                if (v & PAT_SCL && rise) CHECK(ns - rise >= least[k].start);  // STOP's and repeated START's setup
                if (!(v & PAT_SCL)) CHECK(ns - fall >= 40);
                sda_at = ns;
            }
            was = v;
            now += pat_clocks(src.word[i]);
        }
        CHECK(n == 5 * 9 + 2);  // 5 bytes, a repeated START and a STOP
        for (unsigned i = 1; i < 18; i++) CHECK(rises[i] - rises[i - 1] == least[k].bit);
    }
}

static void test_stretch(void) {
    src_init(&src);
    tell("speed 400000");
    tell("send S50W+ ~20 12+ 34+P");
    uint32_t longest = 0;
    for (unsigned i = 0; i < src.words; i++) {
        if (!(levels(src.word[i]) & PAT_SCL) && pat_clocks(src.word[i]) > longest) longest = pat_clocks(src.word[i]);
    }
    CHECK(longest >= 20 * 102 && longest < 23 * 102);
}

static void test_uart(void) {
    src_init(&src);
    tell("speed 1000000");
    CHECK(!strcmp(tell("script uart"), "ok") && !strcmp(said(), "U55 U41 U0D"));
    uint32_t n = sample(10, true);  // 10.2 samples a bit
    struct dig sda = {sda_bits, n};
    struct dec_result r = {items, 200, 0, false, 0, 0, 0, 0};
    uart_decode(&sda, 10.2f, &(struct uart_fmt){8, UART_PARITY_NONE, 1}, &r);
    CHECK(r.n == 3 && items[0].value == 0x55 && items[1].value == 0x41 && items[2].value == 0x0D);
    for (unsigned i = 0; i < r.n; i++) CHECK(!items[i].flags);
    CHECK(dig_find(&(struct dig){scl_bits, n}, 0, 0) == n);
}

static void test_refused(void) {
    static const char *const bad[] = {
        "send ", "send 12+P", "send S50W+", "send S50+P", "send S80W+P", "send S50WP", "send S50W+ 1+P", "send S50W+ 12P", "send S50W+ 12+",
        "send S50W+ 12/8P", "send S50W+ 12/3 34+P", "send S50W+ ^X12+P", "send S50W+ ^D12/3P", "send S50W+ ~0 12+P", "send S50W+ ~10001 12+P",
        "send S50W+ ~5P", "send S#W+P", "send SS50W+P", "send P", "send S50W+ U41 P", "send SU41", "send U4", "send S50W+PP", "send S50W+P ~5",
        "send S50W+PS", "send \"", "speed 9999", "speed 3400001", "speed", "speed 1e5", "speed 99999999999", "pause 100001", "pause -1", "mode x", "swap",
        "script", "script x", "script nack 3", "script write 0", "script write 33", "script write 1x", "Run", "", "speed  100000",
    };
    src_init(&src);
    tell("send S50W+ #+P");
    uint32_t words = src.words, first = src.word[0];
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        bool ok = !strncmp(tell("%s", bad[i]), "error ", 6);
        CHECK(ok);
        if (!ok) printf("  taken: %s\n", bad[i]);
        CHECK(!strcmp(src.text, "S50W+ #+P") && src.words == words && src.word[0] == first);
    }
    // 64 bytes at most; with every byte stretched, spiked and between a START and a STOP they still fit, and end within 0.9 s
    char text[SRC_LINE] = "send S50W+";
    for (int i = 0; i < 63; i++) strcat(text, "12+");
    CHECK(!strcmp(tell("%sP", text), "ok"));
    CHECK(!strncmp(tell("%s12+P", text), "error ", 6));
    src_init(&src);
    tell("speed 10000");
    for (unsigned i = 0; i < PAT_ITEMS; i++) {
        src.script.item[i] = (struct pat_item){.value = 0xAA, .bits = 8, .start = true, .stop = true, .addr = true, .spike_sda = true,
                                               .spike_scl = true, .stretch_us = PAT_STRETCH_US_MAX};
    }
    src.script.n = PAT_ITEMS;
    CHECK(!strcmp(tell("pause 100000"), "ok"));
    uint64_t clocks = 0;
    for (unsigned i = 0; i < src.words; i++) clocks += pat_clocks(src.word[i]);
    CHECK(clocks < PAT_CLK_HZ / 10ULL * 9);
    // Open drain's speed, either way round
    src_init(&src);
    tell("speed 400000");
    CHECK(!strncmp(tell("mode opendrain"), "error ", 6) && !src.cfg.open_drain);
    tell("speed 100000");
    CHECK(!strcmp(tell("mode opendrain"), "ok"));
    CHECK(!strncmp(tell("speed 100001"), "error ", 6) && src.cfg.speed == 100000);
}

static void test_run(void) {
    src_init(&src);
    started = left = 0;
    CHECK(strstr(tell("id"), "ok FreeHDS-I2C-source 1 SCL=GP12 SDA=GP13 clock=102000000"));
    CHECK(strstr(tell("status"), "ok state=idle mode=pushpull speed=100000 actual=100000 swap=off pause=1000 scl=1 sda=1 count=0 "
                                 "script=\"S50W+ 12+ 34+ 56+P\" last=\"\""));
    tell("script count");
    CHECK(!strcmp(tell("run"), "ok") && started == 1 && src.state == SRC_RUN);
    // What is sent is the number before it, past 255 too; status shows the last one that went out whole
    char want[40];
    for (unsigned i = 0; i < 300; i++) {
        snprintf(want, sizeof want, "S50W+ %02X+P", i & 0xFFU);
        CHECK(!strcmp(decoded(false), want));
        CHECK(src_sent(&src));
        CHECK(src.count == i + 1 && strstr(tell("status"), want));
    }
    CHECK(strstr(tell("speed 400000"), "error busy") && strstr(tell("run"), "error busy") && strstr(tell("leave"), "error busy") && !left);
    CHECK(!strcmp(tell("stop"), "ok") && strstr(tell("status"), "state=stopping"));
    CHECK(!src_sent(&src) && strstr(tell("status"), "state=idle") && src.count == 301);
    CHECK(!strcmp(tell("once"), "ok") && started == 2 && !strcmp(decoded(false), "S50W+ 2D+P"));
    CHECK(!src_sent(&src) && src.state == SRC_IDLE && src.count == 302);
    tell("run");
    src_dropped(&src);
    CHECK(src.state == SRC_IDLE && src.count == 302);
    CHECK(!strcmp(tell("leave"), "ok") && left == 1);
    CHECK(strstr(tell("help"), "\nok") && strstr(tell("list"), "split") && strlen(reply) < sizeof reply - 200 && !strcmp(reply + strlen(reply) - 3, "\nok"));
    // The fullest status is whole
    char text[SRC_LINE] = "send S50W+";
    for (int i = 0; i < 63; i++) strcat(text, " ^D12+");
    CHECK(!strcmp(tell("%sP", text), "ok"));
    src_sent(&src);
    CHECK(tell("status")[strlen(reply) - 1] == '"' && strstr(reply, "12+P\""));
}

int main(void) {
    test_scripts();
    test_cut();
    test_spike();
    test_times();
    test_stretch();
    test_uart();
    test_refused();
    test_run();
    printf("%d checks, %d failures\n", checks, failures);
    return failures != 0;
}
