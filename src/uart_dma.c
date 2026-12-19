// USART0's reception by DMA0 channel 4 (User Manual 10.3: USART0_RX is channel 4; the LCD flush uses channel 0), circular,
// into a RAM ring that uart_rx.c drains. Shared by the main image and the loader; stage 0 does not receive.
#include "uart_dma.h"

#include "hw.h"
#include "uart_rx.h"

#define CH 4U
#define CH_FTF DMA_INTF_FTFIF(CH)

static uint8_t ring[UART_RX_RING] __attribute__((aligned(4)));
static struct uart_rx rx;

// Very high priority: the LCD flush (channel 0, memory to memory, 19200 half-words) would otherwise take every bus slot
// for milliseconds and the USART's byte, one deep, would be overrun (a byte is 6.7 us at 1.5 Mbaud).
void uart_dma_start(void) {
    RCU_AHBEN |= RCU_AHBEN_DMA0;
    uart_rx_init(&rx, ring, UART_RX_RING);
    DMA_CHCTL(DMA0, CH) = 0;
    DMA_INTC(DMA0) = DMA_INTC_ALL(CH);
    DMA_CHPADDR(DMA0, CH) = (uint32_t)(uintptr_t)&USART_DATA(USART0);
    DMA_CHMADDR(DMA0, CH) = (uint32_t)(uintptr_t)ring;
    DMA_CHCNT(DMA0, CH) = UART_RX_RING;
    uint32_t ctl = DMA_CHCTL_PRIO_VHIGH | DMA_CHCTL_CMEN | DMA_CHCTL_MNAGA;  // 8 bits both sides, peripheral to memory
    DMA_CHCTL(DMA0, CH) = ctl;
    DMA_CHCTL(DMA0, CH) = ctl | DMA_CHCTL_CHEN;
    USART_CTL0(USART0) &= ~USART_CTL0_RBNEIE;  // no interrupt per byte
    USART_CTL2(USART0) |= USART_CTL2_DENR;
}

struct uart_stats *uart_dma_stats(void) { return &rx.st; }
void uart_dma_set_ctl(uart_rx_ctl ctl) { rx.ctl = ctl; }
#ifndef FLASH_FOR_LOADER
void uart_dma_set_room(uart_rx_room room) { rx.room = room; }
#endif

uint32_t uart_dma_poll(uart_rx_sink sink) {
    // The error flags are sticky: this read, followed by the DMA's next read of DATA, clears them (GD32F30x User Manual
    // Rev 3.4 p. 457: FERR, NERR, ORERR). Read before the count: uart_rx_poll counts a flag seen again with no new byte once.
    uint32_t stat = USART_STAT0(USART0);
    uint32_t cnt, tc, tc2;
    do {  // the flag and the count from one moment: a wrap between the reads is read again
        tc = DMA_INTF(DMA0) & CH_FTF;
        cnt = DMA_CHCNT(DMA0, CH);
        tc2 = DMA_INTF(DMA0) & CH_FTF;
    } while (tc != tc2);
    if (tc) DMA_INTC(DMA0) = CH_FTF;
    return uart_rx_poll(&rx, cnt, tc != 0, (stat & (USART_STAT0_FERR | USART_STAT0_NERR)) != 0,
                        (stat & USART_STAT0_ORERR) != 0, sink);
}
