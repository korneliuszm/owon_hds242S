// What modes.c takes from board.h beside fake_scope_env.h's (which keeps the real board.h out): the key light's pin
#ifndef FAKE_MODES_ENV_H
#define FAKE_MODES_ENV_H

#include <stdbool.h>

void board_run_led_init(bool running);
void board_run_led(bool running);

#endif
