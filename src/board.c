#include "board.h"

#include "hw.h"
#include "keys.h"

static volatile uint32_t millis;

void board_power_hold(void) {
    RCU_APB2EN |= RCU_APB2_PA;
    gpio_set(POWER_HOLD_PORT, POWER_HOLD_PIN);  // level first, so the pin never drives low
    gpio_config(POWER_HOLD_PORT, POWER_HOLD_PIN, GPIO_OUT_PP | GPIO_2MHZ);
    gpio_config(POWER_KEY_PORT, POWER_KEY_PIN, GPIO_IN_PULLDOWN);
}

void board_power_off(void) {
    gpio_clear(POWER_HOLD_PORT, POWER_HOLD_PIN);
    for (;;) {
        board_watchdog_feed();  // stay put until the rail drops (it may hold while the key is down)
    }
}

bool board_power_key(void) { return gpio_read(POWER_KEY_PORT, POWER_KEY_PIN); }

// Stock: push-pull, 2 MHz (0803F7B4); low while running, high when stopped (0803F748). Low lights it (owner).
void board_run_led_init(bool running) {
    RCU_APB2EN |= RCU_APB2_PB;
    board_run_led(running);  // level first: the bootloader leaves PB9 open-drain low
    gpio_config(RUN_LED_PORT, RUN_LED_PIN, GPIO_OUT_PP | GPIO_2MHZ);
}

void board_run_led(bool running) {
    if (running) {
        gpio_clear(RUN_LED_PORT, RUN_LED_PIN);
    } else {
        gpio_set(RUN_LED_PORT, RUN_LED_PIN);
    }
}

// The bootloader starts FWDGT (about 19 s) before jumping here; it can't be stopped, only fed.
void board_watchdog_feed(void) { fwdgt_reload(); }

// 1 ms SysTick from whatever clock the bootloader left, read from the RCU registers.
void board_tick_start(void) {
    SysTick_Config(rcu_ck_ahb() / 1000U);
    __enable_irq();
}

uint32_t board_millis(void) { return millis; }

// Sleep until the next interrupt (the 1 ms tick at the latest). Not with a debugger attached: SWD reads of a
// sleeping core can fail, and C_DEBUGEN stays set until a power cycle.
void board_idle(void) {
    if (!(CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk)) __WFI();
}

void SysTick_Handler(void) {
    millis++;
    keys_tick();
}
