/* RAM stub: read the FPGA configuration flash (GD25Q16 on SPI1, CS = PB12)
 * through the GD32F303's own SPI peripheral, as Owon's bootloader does.
 * Called by OpenOCD with r0 = flash address, r1 = RAM buffer, r2 = length;
 * ends with a breakpoint. Only reads (command 0x03), never writes the flash.
 * Pins and SPI settings taken from the V12.1 bootloader (0x08000E38). */
#include <stdint.h>

#define REG(a) (*(volatile uint32_t *)(a))
#define RCU_APB2EN  REG(0x40021018)
#define RCU_APB1EN  REG(0x4002101C)
#define GPIOB_CTL1  REG(0x40010C04)
#define GPIOB_BOP   REG(0x40010C10)
#define GPIOB_BC    REG(0x40010C14)
#define SPI1_CTL0   REG(0x40003800)
#define SPI1_STAT   REG(0x40003808)
#define SPI1_DATA   REG(0x4000380C)
#define CS          (1u << 12)

static uint8_t xfer(uint8_t v)
{
    while (!(SPI1_STAT & 2)) {}        /* TBE */
    SPI1_DATA = v;
    while (!(SPI1_STAT & 1)) {}        /* RBNE */
    return (uint8_t)SPI1_DATA;
}

__attribute__((naked, section(".entry"))) void entry(void)
{
    __asm volatile("bl spiread\n bkpt #0\n");
}

void spiread(uint32_t addr, uint8_t *buf, uint32_t len)
{
    RCU_APB2EN |= 1u << 3;             /* GPIOB */
    RCU_APB1EN |= 1u << 14;            /* SPI1 */
    GPIOB_BOP = CS;                    /* CS high before reconfiguring */
    /* PB12 out PP 50 MHz, PB13 SCK AF PP, PB14 MISO input, PB15 MOSI AF PP */
    GPIOB_CTL1 = (GPIOB_CTL1 & 0x0000FFFFu) | 0xB4B30000u;
    SPI1_CTL0 = 0;
    /* master, NSS soft + internal high, f/8, mode 0, 8 bit, then enable */
    SPI1_CTL0 = 0x0004 | 0x0100 | 0x0200 | (2u << 3);
    SPI1_CTL0 |= 0x0040;
    (void)SPI1_DATA;

    GPIOB_BC = CS;
    xfer(0x03);
    xfer((uint8_t)(addr >> 16));
    xfer((uint8_t)(addr >> 8));
    xfer((uint8_t)addr);
    while (len--)
        *buf++ = xfer(0xFF);
    while (SPI1_STAT & 0x80) {}        /* not busy */
    GPIOB_BOP = CS;
}
