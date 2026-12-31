// bench/i2c-source/ as a program on this machine, for test_i2cbench.py: a command a line in, the source's reply out. Each
// `pattern` answers the transaction under way as "gp12,gp13,clocks ..." (- while idle) and counts it as sent.
#include <stdio.h>
#include <string.h>

#include "../bench/i2c-source/command.h"

static struct source src;

static void start(struct source *s) { (void)s; }
static unsigned lines(void) { return 3; }
static void leave(void) {}
static const struct src_hw hw = {.pins = "SCL=GP12 SDA=GP13", .start = start, .lines = lines, .leave = leave};

int main(void) {
    static char line[SRC_LINE], reply[SRC_REPLY];
    src_init(&src);
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\n")] = 0;
        if (strcmp(line, "pattern") != 0) {
            src_command(&src, &hw, line, reply, sizeof reply);
            puts(reply);
        } else if (src.state == SRC_IDLE) {
            puts("-");
        } else {
            unsigned flip = src.cfg.open_drain ? 3U : 0U;
            for (unsigned i = 0; i < src.words; i++) {
                unsigned v = src.word[i] ^ flip;
                printf("%s%u,%u,%lu", i ? " " : "", v & 1U, v >> 1 & 1U, (unsigned long)pat_clocks(src.word[i]));
            }
            puts("");
            src_sent(&src);
        }
        fflush(stdout);
    }
    return 0;
}
