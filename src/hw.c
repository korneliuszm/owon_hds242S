#include "hw.h"

#include "board.h"

#include "uart_baud.h"

void gpio_config(uint32_t port, uint32_t pins, uint32_t mode) {
    for (uint32_t i = 0; i < 16U; i++) {
        uint32_t bit = 1U << i;
        if (!(pins & bit)) continue;
        volatile uint32_t *ctl = i < 8U ? &GPIO_CTL0(port) : &GPIO_CTL1(port);
        uint32_t shift = (i & 7U) * 4U;
        uint32_t m = __get_PRIMASK();  // SysTick's key scan rewrites ports C and E too (review P8)
        __disable_irq();
        uint32_t v = (*ctl & ~(0xFU << shift)) | ((mode & 0xFU) << shift);
        if (mode == GPIO_IN_PULLUP) GPIO_BOP(port) = bit;  // the pull follows the OCTL bit
        if (mode == GPIO_IN_PULLDOWN) GPIO_BC(port) = bit;
        *ctl = v;
        __set_PRIMASK(m);
    }
}

void usart_init(uint32_t usart, uint32_t baud) {
    uint32_t clk;
    if (usart == USART0) {
        RCU_APB2RST |= RCU_APB2_USART0;
        RCU_APB2RST &= ~RCU_APB2_USART0;
        clk = rcu_ck_apb2();
    } else {
        RCU_APB1RST |= RCU_APB1_USART1;
        RCU_APB1RST &= ~RCU_APB1_USART1;
        clk = rcu_ck_apb1();
    }
    USART_BAUD(usart) = ub_div(clk, baud) & 0xFFFFU;  // INTDIV[15:4], FRADIV[3:0]
    USART_CTL0(usart) |= USART_CTL0_REN;  // one bit at a time, UEN last, as the image has always done
    USART_CTL0(usart) |= USART_CTL0_TEN;
    USART_CTL0(usart) |= USART_CTL0_RBNEIE;
    USART_CTL0(usart) |= USART_CTL0_UEN;
}

uint32_t rcu_ck_sys(void) {
    uint32_t cfg0 = RCU_CFG0;
    switch (cfg0 & RCU_CFG0_SCSS) {
    case 1U << 2:
        return HXTAL_HZ;
    case RCU_SCSS_PLL:
        break;
    default:
        return IRC8M_HZ;
    }
    uint32_t src = IRC8M_HZ / 2U;
    if (cfg0 & RCU_CFG0_PLLSEL) {
        src = (RCU_CFG1 & RCU_CFG1_PLLPRESEL) ? IRC48M_HZ : HXTAL_HZ;
        if (cfg0 & RCU_CFG0_PREDV0) src /= 2U;
    }
    // PLLMF: bits 21:18, bit 4 in bit 27, bit 5 in bit 30; 0-13 give x2-x15, 14 and 15 x16, then +1, 63 x63
    uint32_t mf = ((cfg0 >> 18) & 0xFU) | ((cfg0 >> 23) & 0x10U) | ((cfg0 >> 25) & 0x20U);
    mf = mf < 15U ? mf + 2U : mf < 63U ? mf + 1U : 63U;
    return src * mf;
}

uint32_t rcu_ck_ahb(void) {
    uint32_t psc = (RCU_CFG0 >> 4) & 0xFU;  // 0xxx: /1, 1000-1011: /2-/16, 1100-1111: /64-/512
    return rcu_ck_sys() >> (psc < 8U ? 0U : psc < 12U ? psc - 7U : psc - 6U);
}

static uint32_t apb(uint32_t psc) { return rcu_ck_ahb() >> (psc < 4U ? 0U : psc - 3U); }  // 0xx /1, 1xx /2-/16
uint32_t rcu_ck_apb1(void) { return apb((RCU_CFG0 >> 8) & 7U); }
uint32_t rcu_ck_apb2(void) { return apb((RCU_CFG0 >> 11) & 7U); }
