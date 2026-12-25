#include "spi_hw.h"

#include "board.h"
#include "gd32f303.h"
#include "hot.h"
#include "hw.h"

#define CS_PIN GPIO_PIN_4
#define BUS_PINS (GPIO_PIN_5 | GPIO_PIN_7)
#define SPIN_MAX 200000U  // polls of a flag before giving up (a byte takes 0.3-0.5 us)
#if SPI_HW_PRESCALER == 4U
#define PSC SPI_CTL0_PSC_DIV4
#elif SPI_HW_PRESCALER == 8U
#define PSC SPI_CTL0_PSC_DIV8
#else
#error "SPI_HW_PRESCALER must be 4 or 8"
#endif

SLOW void spi_hw_init(void) {
    RCU_APB2EN |= RCU_APB2_PA | RCU_APB2_SPI0;
    RCU_APB2RST |= RCU_APB2_SPI0;
    RCU_APB2RST &= ~RCU_APB2_SPI0;
    gpio_set(GPIOA, CS_PIN);  // idle high before the pin drives
    gpio_config(GPIOA, CS_PIN, GPIO_OUT_PP | GPIO_50MHZ);
    gpio_config(GPIOA, BUS_PINS, GPIO_AF_PP | GPIO_50MHZ);
    gpio_config(GPIOA, GPIO_PIN_6, GPIO_IN_FLOATING);
    SPI_CTL0(SPI0) = 0;
    // Master, mode 0, MSB first, software NSS (0x354 as tools/re/spi_xfer.S at /8)
    SPI_CTL0(SPI0) = SPI_CTL0_MSTMOD | PSC | SPI_CTL0_SWNSS | SPI_CTL0_SWNSSEN | SPI_CTL0_SPIEN;
    (void)SPI_DATA(SPI0);  // drop a stale byte
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;  // the cycle counter behind us()
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

uint32_t spi_hw_hz(void) { return rcu_ck_apb2() / SPI_HW_PRESCALER; }

static void select_chip(bool on) {
    if (on) gpio_clear(GPIOA, CS_PIN);
    else gpio_set(GPIOA, CS_PIN);
}

static uint8_t xfer(uint8_t out) {
    uint32_t n = SPIN_MAX;
    while (!(SPI_STAT(SPI0) & SPI_STAT_TBE) && --n) {
    }
    SPI_DATA(SPI0) = out;
    n = SPIN_MAX;
    while (!(SPI_STAT(SPI0) & SPI_STAT_RBNE) && --n) {
    }
    return (uint8_t)SPI_DATA(SPI0);  // reads 0 if the bus never answered: the JEDEC gate then fails
}

// Microseconds from the cycle counter, accumulated so that its 35 s wrap does not matter (called far more often)
static uint32_t us(void) {
    static uint32_t last, acc, rem;
    uint32_t now = DWT->CYCCNT, mhz = rcu_ck_sys() / 1000000U;
    rem += now - last;
    last = now;
    acc += rem / mhz;
    rem %= mhz;
    return acc;
}

const struct df_bus spi_hw_bus = {select_chip, xfer, board_watchdog_feed, us};
