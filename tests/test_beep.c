// Host test of src/beep.c on a fake FPGA register: patterns, one write of 1 while sounding (learnings.md), and
// beep_stop writing the buzzer off whether or not a pattern plays (the jump into the loader and the slot write).
#include <stdio.h>

#include "beep.h"
#include "fpga.h"

static int failures, checks;

#define CHECK(cond)                                                         \
    do {                                                                    \
        checks++;                                                           \
        if (!(cond)) {                                                      \
            failures++;                                                     \
            printf("%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                   \
    } while (0)

static int buzzer = -1, ons, offs;  // the register's value (-1 never written) and the writes of each
void fpga_write(uint8_t index, uint16_t value) {
    if (index != FPGA_BUZZER) return;
    buzzer = value;
    if (value) ons++;
    else offs++;
}
uint16_t fpga_read(uint8_t index) { return index == FPGA_BUZZER && buzzer > 0 ? 1 : 0; }

int main(void) {
    static const uint16_t twice[] = {90, 90, 90};
    beep_set(true);
    CHECK(buzzer == -1);  // turning the setting on or off with nothing playing writes nothing
    beep_set(false);
    CHECK(buzzer == -1);
    beep_set(true);

    beep_key(1000);
    CHECK(buzzer == 1 && ons == 1);
    beep_poll(1049);
    CHECK(buzzer == 1);
    beep_poll(1050);
    CHECK(buzzer == 0 && offs == 1);

    beep_play(twice, 3, 2000);  // on 90, off 90, on 90
    beep_poll(2090);
    CHECK(buzzer == 0);
    beep_poll(2180);
    CHECK(buzzer == 1 && ons == 3);
    beep_play(twice, 3, 2200);  // renewed while on: no second write of 1
    CHECK(ons == 3);
    beep_poll(2290);
    CHECK(buzzer == 0);

    // Busy through the whole pattern, its silences too, and not after it
    beep_stop();
    CHECK(!beep_busy());
    beep_play(twice, 3, 2400);
    beep_poll(2490);
    CHECK(buzzer == 0 && beep_busy());
    beep_poll(2580), beep_poll(2670);
    CHECK(buzzer == 0 && !beep_busy());

    // Stopped mid-sound, with no beep_poll after it (the main loop is left): off at once
    beep_key(3000);
    CHECK(buzzer == 1);
    beep_stop();
    CHECK(buzzer == 0);
    int o = offs;
    beep_poll(4000);  // nothing left to end
    CHECK(offs == o);

    // Nothing playing: beep_stop still writes the buzzer off
    beep_stop();
    CHECK(buzzer == 0 && offs == o + 1);

    printf("beep: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
