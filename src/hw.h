// Small drivers on our own register definitions (gd32f303.h): GPIO pin setup, USART setup, clock query.
#ifndef HW_H
#define HW_H

#include <stdint.h>

#include "gd32f303.h"

// gpio_config modes: the pin's 4-bit CTL/MD field; inputs with pull also set (up) or clear (down) OCTL
#define GPIO_2MHZ 0x2U
#define GPIO_50MHZ 0x3U
#define GPIO_OUT_PP 0x0U  // output modes: OR one speed in
#define GPIO_OUT_OD 0x4U
#define GPIO_AF_PP 0x8U
#define GPIO_IN_FLOATING 0x4U
#define GPIO_IN_PULLUP 0x18U
#define GPIO_IN_PULLDOWN 0x28U

void gpio_config(uint32_t port, uint32_t pins, uint32_t mode);  // one CTL write per pin, low pins first
static inline void gpio_set(uint32_t port, uint32_t pins) { GPIO_BOP(port) = pins; }
static inline void gpio_clear(uint32_t port, uint32_t pins) { GPIO_BC(port) = pins; }
static inline int gpio_read(uint32_t port, uint32_t pin) { return (GPIO_ISTAT(port) & pin) != 0U; }

// Resets the USART through the RCU, sets 16x oversampled baud from its bus clock, 8N1, RX interrupt on
void usart_init(uint32_t usart, uint32_t baud);

// Clock tree as the RCU registers say (whatever the bootloader set up), in Hz
uint32_t rcu_ck_sys(void);
uint32_t rcu_ck_ahb(void);
uint32_t rcu_ck_apb1(void);
uint32_t rcu_ck_apb2(void);

static inline void fwdgt_reload(void) { FWDGT_CTL = FWDGT_KEY_RELOAD; }

#endif
