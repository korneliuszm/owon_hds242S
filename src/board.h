// HDS25S board (HDS200-MAIN-V3.3.2): pins and board-level control. Evidence: docs/re/ and docs/hardware/.
#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>
#include <stdint.h>

#define POWER_HOLD_PORT GPIOA  // PA1 high keeps the board powered (stock app 0803E57C)
#define POWER_HOLD_PIN GPIO_PIN_1
#define POWER_KEY_PORT GPIOA  // PA0, pull-down input in stock: pressed reads high (likely)
#define POWER_KEY_PIN GPIO_PIN_0
#define RUN_LED_PORT GPIOB  // PB9: the Play/Pause key's light, lit while low (owner, 2026-11-29)
#define RUN_LED_PIN GPIO_PIN_9

// Every peripheral IRQ gets this priority, so none preempts another; SysTick (15) sits below them. Set before
// enabling: the bootloader may leave other values. Bounds the stack (ld/app.ld reservation).
#define IRQ_PRIO 8U

void board_power_hold(void);
void board_power_off(void);
bool board_power_key(void);
void board_run_led_init(bool running);  // PB9 only; PB5-PB8 belong to the meter selector (meter.c)
void board_run_led(bool running);
void board_watchdog_feed(void);
void board_tick_start(void);
uint32_t board_millis(void);
void board_idle(void);

#endif
