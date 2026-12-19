#include "keys.h"

#include "hw.h"

// Group A: PC0, PC1, PC2, PC15. Group B: PC13, PC14 (port C) and PE0, PE1 (port E).
#define A_C (GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_15)
#define B_C (GPIO_PIN_13 | GPIO_PIN_14)
#define B_E (GPIO_PIN_0 | GPIO_PIN_1)

static const uint16_t codes[20] = {
    0x37B, 0x3BB, 0x3DB, 0x3EB, 0x377, 0x3B7, 0x3D7, 0x3E7, 0x2FF, 0x1FF,
    0x3BE, 0x3BD, 0x37E, 0x3DE, 0x3EE, 0x3ED, 0x37D, 0x3DD, 0x35E, 0x3BC,
};

static volatile uint16_t last = KEYS_IDLE;
static uint16_t code;
static uint32_t tick;

static int low(uint32_t port, uint32_t pin) { return !gpio_read(port, pin); }

static void a_drive_b_read(void) {
    gpio_clear(GPIOC, A_C);
    gpio_config(GPIOC, A_C, GPIO_OUT_OD | GPIO_50MHZ);
    gpio_config(GPIOC, B_C, GPIO_IN_PULLUP);
    gpio_config(GPIOE, B_E, GPIO_IN_PULLUP);
}

static void b_drive_a_read(void) {
    gpio_clear(GPIOC, B_C);
    gpio_clear(GPIOE, B_E);
    gpio_config(GPIOC, B_C, GPIO_OUT_OD | GPIO_50MHZ);
    gpio_config(GPIOE, B_E, GPIO_OUT_OD | GPIO_50MHZ);
    gpio_config(GPIOC, A_C, GPIO_IN_PULLUP);
}

static void idle(void) {
    gpio_set(GPIOC, A_C);
    gpio_config(GPIOC, A_C, GPIO_OUT_OD | GPIO_50MHZ);
    gpio_config(GPIOC, B_C, GPIO_IN_PULLUP);
    gpio_config(GPIOE, B_E, GPIO_IN_PULLUP);
}

void keys_init(void) {
    RCU_APB2EN |= RCU_APB2_PC;
    RCU_APB2EN |= RCU_APB2_PE;
    idle();
}

// One step per ms on ms 0-3 of every 20 ms, each step reading what the previous one set up.
void keys_tick(void) {
    switch (tick++ % 20U) {
    case 0:
        idle();
        code = KEYS_IDLE;
        break;
    case 1:
        if (low(GPIOC, GPIO_PIN_14)) code &= ~0x100U;
        if (low(GPIOC, GPIO_PIN_13)) code &= ~0x200U;
        if (code != KEYS_IDLE) {  // a key straight to ground: done
            last = code;
            tick = 20;
            break;
        }
        a_drive_b_read();
        break;
    case 2:
        if (low(GPIOC, GPIO_PIN_14)) code &= ~0x01U;
        if (low(GPIOC, GPIO_PIN_13)) code &= ~0x02U;
        if (low(GPIOE, GPIO_PIN_1)) code &= ~0x04U;
        if (low(GPIOE, GPIO_PIN_0)) code &= ~0x08U;
        b_drive_a_read();
        break;
    case 3:
        if (low(GPIOC, GPIO_PIN_0)) code &= ~0x10U;
        if (low(GPIOC, GPIO_PIN_1)) code &= ~0x20U;
        if (low(GPIOC, GPIO_PIN_2)) code &= ~0x40U;
        if (low(GPIOC, GPIO_PIN_15)) code &= ~0x80U;
        last = code;
        idle();
        break;
    default:
        break;
    }
}

uint16_t keys_code(void) { return last; }

int keys_number(uint16_t c) {
    for (int i = 0; i < 20; i++) {
        if (codes[i] == c) return i + 1;
    }
    return 0;
}
