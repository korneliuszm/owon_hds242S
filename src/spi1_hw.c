#include "spi1_hw.h"

#include "board.h"
#include "gd32f303.h"
#include "hw.h"
#include "spi_hw.h"

#define CS_PIN GPIO_PIN_12
#define SPIN_MAX 200000U  // polls of a flag before giving up (a byte takes 1.1 us)

void spi1_hw_hold(bool on) {
    if (!on) {
        gpio_config(GPIOB, CS_PIN | GPIO_PIN_13 | GPIO_PIN_14 | GPIO_PIN_15, GPIO_IN_FLOATING);
        SPI_CTL0(SPI1) = 0;
        return;
    }
    RCU_APB2EN |= RCU_APB2_PB;
    RCU_APB1EN |= RCU_APB1_SPI1;
    gpio_set(GPIOB, CS_PIN);  // idle high before the pin drives
    gpio_config(GPIOB, CS_PIN, GPIO_OUT_PP | GPIO_50MHZ);
    // Master, mode 0, PCLK1 / 8 = 7.5 MHz: as tools/re/spiflash.py has read this chip
    SPI_CTL0(SPI1) = 0;
    SPI_CTL0(SPI1) = SPI_CTL0_MSTMOD | SPI_CTL0_PSC_DIV8 | SPI_CTL0_SWNSS | SPI_CTL0_SWNSSEN | SPI_CTL0_SPIEN;
    gpio_config(GPIOB, GPIO_PIN_13 | GPIO_PIN_15, GPIO_AF_PP | GPIO_50MHZ);
    (void)SPI_DATA(SPI1);  // drop a stale byte
}

static void select_chip(bool on) {
    if (on) gpio_clear(GPIOB, CS_PIN);
    else gpio_set(GPIOB, CS_PIN);
}

static uint8_t xfer(uint8_t out) {
    uint32_t n = SPIN_MAX;
    while (!(SPI_STAT(SPI1) & SPI_STAT_TBE) && --n) {
    }
    SPI_DATA(SPI1) = out;
    n = SPIN_MAX;
    while (!(SPI_STAT(SPI1) & SPI_STAT_RBNE) && --n) {
    }
    return (uint8_t)SPI_DATA(SPI1);
}

static uint32_t us(void) { return spi_hw_bus.us(); }

const struct df_bus spi1_hw_bus = {select_chip, xfer, board_watchdog_feed, us};
