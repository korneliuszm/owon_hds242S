// GD32F303VE registers this firmware uses, written from the GD32F30x User Manual Rev 3.4 (section per block).
// Our own definitions: no GigaDevice library code may be used here (its licence bars combining with the GPL).
#ifndef GD32F303_H
#define GD32F303_H

#include <stdint.h>

// Interrupt numbers: Cortex-M4 exceptions, then the peripheral IRQs startup.c vectors (table 7-2)
typedef enum {
    NonMaskableInt_IRQn = -14,
    HardFault_IRQn = -13,
    MemoryManagement_IRQn = -12,
    BusFault_IRQn = -11,
    UsageFault_IRQn = -10,
    SVCall_IRQn = -5,
    DebugMonitor_IRQn = -4,
    PendSV_IRQn = -2,
    SysTick_IRQn = -1,
    USBD_LP_CAN0_RX0_IRQn = 20,
    USART0_IRQn = 37,
    USART1_IRQn = 38,
} IRQn_Type;

// CMSIS core configuration: Cortex-M4 r0p1 with MPU and FPU, 4 priority bits
#define __CM4_REV 0x0001U
#define __MPU_PRESENT 1U
#define __NVIC_PRIO_BITS 4U
#define __Vendor_SysTickConfig 0U
#define __FPU_PRESENT 1U
#include "core_cm4.h"

#define REG32(addr) (*(volatile uint32_t *)(uintptr_t)(addr))

// Clock sources (5.3): internal 8 MHz and 48 MHz RC, the board's 12 MHz crystal (X2)
#define IRC8M_HZ 8000000U
#define IRC48M_HZ 48000000U
#define HXTAL_HZ 12000000U

// RCU, HD/XD line (5.3)
#define RCU_BASE 0x40021000U
#define RCU_CTL REG32(RCU_BASE + 0x00U)
#define RCU_CFG0 REG32(RCU_BASE + 0x04U)
#define RCU_APB2RST REG32(RCU_BASE + 0x0CU)
#define RCU_APB1RST REG32(RCU_BASE + 0x10U)
#define RCU_AHBEN REG32(RCU_BASE + 0x14U)
#define RCU_APB2EN REG32(RCU_BASE + 0x18U)
#define RCU_APB1EN REG32(RCU_BASE + 0x1CU)
#define RCU_RSTSCK REG32(RCU_BASE + 0x24U)
#define RCU_CFG1 REG32(RCU_BASE + 0x2CU)

#define RCU_CFG0_SCSS (3U << 2)  // system clock in use: 0 IRC8M, 1 HXTAL, 2 PLL
#define RCU_SCSS_PLL (2U << 2)
#define RCU_CFG0_PLLSEL (1U << 16)   // PLL source: 0 IRC8M/2, 1 HXTAL or IRC48M (CFG1 PLLPRESEL)
#define RCU_CFG0_PREDV0 (1U << 17)   // PLL source divided by 2
#define RCU_CFG0_USBDPSC (3U << 22)  // USBDPSC[1:0]; USBDPSC[2] is bit 31
#define RCU_USBDPSC_DIV2_5 (2U << 22)
#define RCU_CFG1_PLLPRESEL (1U << 30)  // 0 HXTAL, 1 IRC48M

#define RCU_APB2_PA (1U << 2)  // same bit in APB2EN and APB2RST
#define RCU_APB2_PB (1U << 3)
#define RCU_APB2_PC (1U << 4)
#define RCU_APB2_PD (1U << 5)
#define RCU_APB2_PE (1U << 6)
#define RCU_APB2_USART0 (1U << 14)
#define RCU_APB2_SPI0 (1U << 12)  // same bit in APB2EN and APB2RST
#define RCU_APB1_SPI1 (1U << 14)
#define RCU_APB1_USART1 (1U << 17)  // same bit in APB1EN and APB1RST
#define RCU_APB1_USBD (1U << 23)
#define RCU_AHBEN_EXMC (1U << 8)
#define RCU_AHBEN_DMA0 (1U << 0)

#define RCU_RSTSCK_RSTFC (1U << 24)  // write 1: clear the reset flags
#define RCU_RSTSCK_EPRSTF (1U << 26)
#define RCU_RSTSCK_PORRSTF (1U << 27)
#define RCU_RSTSCK_SWRSTF (1U << 28)
#define RCU_RSTSCK_FWDGTRSTF (1U << 29)
#define RCU_RSTSCK_WWDGTRSTF (1U << 30)
#define RCU_RSTSCK_LPRSTF (1U << 31)

#define RCU_CFG0_ADCPSC_LO (3U << 14)  // ADCPSC[1:0]; ADCPSC[2] is bit 28, ADCPSC[3] is RCU_CFG1 bit 29
#define RCU_CFG0_ADCPSC_2 (1U << 28)
#define RCU_APB2_ADC0 (1U << 9)

// ADC0 (12.7). The inserted group is the STM32F1 layout, checked on the chip (2026-11-29): SWICST starts
// it, EOIC ends it, results in IDATA0-3; the Rev 3.4 manual's register pages omit it.
#define ADC0_BASE 0x40012400U
#define ADC0_STAT REG32(ADC0_BASE + 0x00U)
#define ADC0_CTL0 REG32(ADC0_BASE + 0x04U)
#define ADC0_CTL1 REG32(ADC0_BASE + 0x08U)
#define ADC0_SAMPT0 REG32(ADC0_BASE + 0x0CU)  // channels 10-17, 3 bits each
#define ADC0_ISQ REG32(ADC0_BASE + 0x38U)     // inserted sequence: IL[21:20], ranks in 5-bit fields
#define ADC0_IDATA0 REG32(ADC0_BASE + 0x3CU)
#define ADC0_IDATA1 REG32(ADC0_BASE + 0x40U)  // the second and third inserted conversions, in sequence order
#define ADC0_IDATA2 REG32(ADC0_BASE + 0x44U)
#define ADC_STAT_EOIC (1U << 2)
#define ADC_CTL1_ADCON (1U << 0)
#define ADC_CTL1_CLB (1U << 2)     // calibration, cleared by hardware when done
#define ADC_CTL1_RSTCLB (1U << 3)  // reset calibration, cleared by hardware
#define ADC_CTL1_SWICST (1U << 21)
#define ADC_CTL1_TSVREN (1U << 23)  // channels 16 (temperature sensor) and 17 (VREFINT) of ADC0

// GPIO (8.5): ports are base addresses
#define GPIOA 0x40010800U
#define GPIOB 0x40010C00U
#define GPIOC 0x40011000U
#define GPIOD 0x40011400U
#define GPIOE 0x40011800U
#define GPIO_CTL0(port) REG32((port) + 0x00U)  // pins 0-7, 4 bits each: CTL[1:0] MD[1:0]
#define GPIO_CTL1(port) REG32((port) + 0x04U)  // pins 8-15
#define GPIO_ISTAT(port) REG32((port) + 0x08U)
#define GPIO_OCTL(port) REG32((port) + 0x0CU)
#define GPIO_BOP(port) REG32((port) + 0x10U)  // write 1: set the pin
#define GPIO_BC(port) REG32((port) + 0x14U)   // write 1: clear the pin
#define GPIO_PIN(n) (1U << (n))
#define GPIO_PIN_0 GPIO_PIN(0)
#define GPIO_PIN_1 GPIO_PIN(1)
#define GPIO_PIN_2 GPIO_PIN(2)
#define GPIO_PIN_3 GPIO_PIN(3)
#define GPIO_PIN_4 GPIO_PIN(4)
#define GPIO_PIN_5 GPIO_PIN(5)
#define GPIO_PIN_6 GPIO_PIN(6)
#define GPIO_PIN_7 GPIO_PIN(7)
#define GPIO_PIN_8 GPIO_PIN(8)
#define GPIO_PIN_9 GPIO_PIN(9)
#define GPIO_PIN_10 GPIO_PIN(10)
#define GPIO_PIN_12 GPIO_PIN(12)
#define GPIO_PIN_13 GPIO_PIN(13)
#define GPIO_PIN_14 GPIO_PIN(14)
#define GPIO_PIN_15 GPIO_PIN(15)

// USART (17.4)
#define USART0 0x40013800U
#define USART1 0x40004400U
#define USART_STAT0(u) REG32((u) + 0x00U)
#define USART_DATA(u) REG32((u) + 0x04U)
#define USART_BAUD(u) REG32((u) + 0x08U)
#define USART_CTL0(u) REG32((u) + 0x0CU)
#define USART_CTL2(u) REG32((u) + 0x14U)
#define USART_CTL2_DENR (1U << 6)  // DMA request on a received byte
#define USART_CTL2_DENT (1U << 7)  // DMA request when the data register is empty
#define USART_STAT0_PERR (1U << 0)
#define USART_STAT0_FERR (1U << 1)
#define USART_STAT0_NERR (1U << 2)
#define USART_STAT0_ORERR (1U << 3)
#define USART_STAT0_RBNE (1U << 5)
#define USART_STAT0_TC (1U << 6)
#define USART_STAT0_TBE (1U << 7)
#define USART_CTL0_REN (1U << 2)
#define USART_CTL0_TEN (1U << 3)
#define USART_CTL0_RBNEIE (1U << 5)
#define USART_CTL0_TCIE (1U << 6)
#define USART_CTL0_TBEIE (1U << 7)
#define USART_CTL0_UEN (1U << 13)

// SPI0 (19.5): the data flash's bus, PA4 CS, PA5 SCK, PA6 MISO, PA7 MOSI. Same layout as tools/re/spi_xfer.S uses.
#define SPI0 0x40013000U
#define SPI1 0x40003800U  // the FPGA's configuration flash, PB12-15
#define SPI_CTL0(s) REG32((s) + 0x00U)
#define SPI_STAT(s) REG32((s) + 0x08U)
#define SPI_DATA(s) REG32((s) + 0x0CU)
#define SPI_CTL0_MSTMOD (1U << 2)
#define SPI_CTL0_PSC_DIV4 (1U << 3)  // PSC[2:0] = 1: PCLK/4
#define SPI_CTL0_PSC_DIV8 (2U << 3)  // PSC[2:0] = 2: PCLK/8
#define SPI_CTL0_SPIEN (1U << 6)
#define SPI_CTL0_SWNSS (1U << 8)
#define SPI_CTL0_SWNSSEN (1U << 9)
#define SPI_STAT_RBNE (1U << 0)
#define SPI_STAT_TBE (1U << 1)
#define SPI_STAT_TRANS (1U << 7)

// FWDGT (14.1.4)
#define FWDGT_CTL REG32(0x40003000U)
#define FWDGT_KEY_RELOAD 0xAAAAU

// EXMC NOR/PSRAM bank 0 region 0 (21.4.1)
#define EXMC_SNCTL0 REG32(0xA0000000U)
#define EXMC_SNTCFG0 REG32(0xA0000004U)
#define EXMC_SNWTCFG0 REG32(0xA0000104U)

// DMA0 (10.5), channels 0-6 at 0x14 apart. Memory to memory (M2M): PADDR is the source and MADDR the destination
// with DIR = 0 (the manual leaves the pair unstated; lcd.c checks it on RAM before using the channel on the bus)
#define DMA0 0x40020000U
#define DMA_INTF(d) REG32((d) + 0x00U)
#define DMA_INTC(d) REG32((d) + 0x04U)
#define DMA_CHCTL(d, ch) REG32((d) + 0x08U + 0x14U * (ch))
#define DMA_CHCNT(d, ch) REG32((d) + 0x0CU + 0x14U * (ch))
#define DMA_CHPADDR(d, ch) REG32((d) + 0x10U + 0x14U * (ch))
#define DMA_CHMADDR(d, ch) REG32((d) + 0x14U + 0x14U * (ch))
#define DMA_CHCTL_CHEN (1U << 0)
#define DMA_CHCTL_DIR (1U << 4)    // read from memory, write to the peripheral
#define DMA_CHCTL_CMEN (1U << 5)   // circular: the count reloads
#define DMA_CHCTL_PNAGA (1U << 6)  // peripheral (source in M2M) address increments
#define DMA_CHCTL_MNAGA (1U << 7)  // memory (destination in M2M) address increments
#define DMA_CHCTL_PWIDTH_16 (1U << 8)
#define DMA_CHCTL_MWIDTH_16 (1U << 10)
#define DMA_CHCTL_PRIO_HIGH (2U << 12)
#define DMA_CHCTL_PRIO_VHIGH (3U << 12)
#define DMA_CHCTL_M2M (1U << 14)
#define DMA_INTF_FTFIF(ch) (1U << (4U * (ch) + 1U))  // full transfer finish
#define DMA_INTF_ERRIF(ch) (1U << (4U * (ch) + 3U))  // transfer error
#define DMA_INTC_ALL(ch) (0xFU << (4U * (ch)))       // clear GIF, FTFIF, HTFIF, ERRIF of the channel

// USBD registers and its 512-byte packet buffer, shared with CAN (24.7, memory map)
#define USBD_BASE 0x40005C00U
#define USBD_RAM_BASE 0x40006000U

#endif
