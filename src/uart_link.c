// USART0 (PA9 TX, PA10 RX, 8N1 at UART_LINK_BAUD) on the internal header, where the BLE bridge sits. Reception is DMA
// into a ring (uart_dma.c) that the main loop drains with uart_link_poll(); transmission is DMA0 channel 3 (USART0_TX,
// User Manual table 10-3) in chunks of uart_scpi.c's ring, each ended by the USART's transmission-complete interrupt.
// That interrupt is the one the vector table already has: a DMA vector would change startup.c, which the loaders share.
#include "board.h"
#include "hot.h"
#include "hw.h"
#include "uart_baud.h"
#include "uart_dma.h"
#include "uart_scpi.h"

#define TX_CH 3U
#define TX_CHUNK 256U  // at most this many more bytes after an XOFF: the bridge keeps 3 KB or more of headroom (flow.h)

static volatile uint32_t tx_n;  // bytes of the transfer running, 0: none

static void tx_next(void) {  // in the interrupt
    const uint8_t *p;
    size_t n = uart_scpi_tx_peek(&p, TX_CHUNK);
    if (!n) {
        USART_CTL0(USART0) &= ~USART_CTL0_TCIE;  // TC stays set, so the next kick interrupts at once
        return;
    }
    DMA_CHCTL(DMA0, TX_CH) = 0;
    DMA_INTC(DMA0) = DMA_INTC_ALL(TX_CH);
    DMA_CHMADDR(DMA0, TX_CH) = (uint32_t)(uintptr_t)p;
    DMA_CHCNT(DMA0, TX_CH) = n;
    tx_n = n;
    USART_STAT0(USART0) = ~USART_STAT0_TC;  // TC is cleared by a 0; the other writable flags ignore a 1
    DMA_CHCTL(DMA0, TX_CH) = DMA_CHCTL_DIR | DMA_CHCTL_MNAGA | DMA_CHCTL_PRIO_HIGH | DMA_CHCTL_CHEN;
}

void uart_scpi_kick(void) { USART_CTL0(USART0) |= USART_CTL0_TCIE; }

void USART0_IRQHandler(void) {  // transmission complete only: RBNEIE and TBEIE are off
    if (!(USART_CTL0(USART0) & USART_CTL0_TCIE) || !(USART_STAT0(USART0) & USART_STAT0_TC)) return;
    if (tx_n) {
        if (DMA_CHCNT(DMA0, TX_CH)) {  // the line ran dry while the bus was busy (an LCD flush): not the end yet
            USART_STAT0(USART0) = ~USART_STAT0_TC;
            return;
        }
        uart_scpi_tx_done(tx_n);
        tx_n = 0;
    }
    tx_next();
}

void uart_link_poll(void) {
    uart_scpi_flow_tick(board_millis(), uart_dma_stats());
    uart_dma_poll(uart_scpi_rx);
}
const struct uart_stats *uart_link_stats(void) { return uart_dma_stats(); }

void uart_link_stop_tx(void) {  // before a jump into the loader, whose USART code sends by the CPU
    USART_CTL0(USART0) &= ~USART_CTL0_TCIE;
    for (uint32_t n = 100000U; n && (tx_n || !(USART_STAT0(USART0) & USART_STAT0_TC)); n--) {  // the last byte out
        if (tx_n && !DMA_CHCNT(DMA0, TX_CH) && (USART_STAT0(USART0) & USART_STAT0_TC)) tx_n = 0;
    }
    DMA_CHCTL(DMA0, TX_CH) = 0;
    USART_CTL2(USART0) &= ~USART_CTL2_DENT;
}

SLOW void uart_link_init(void) {
    RCU_APB2EN |= RCU_APB2_PA;
    RCU_APB2EN |= RCU_APB2_USART0;
    usart_init(USART0, UART_LINK_BAUD);  // RCU reset first: drops whatever the bootloader left
    // TX idles high once the pin is the USART's: the bridge reads a low line as "scope off" and sleeps
    gpio_config(GPIOA, GPIO_PIN_9, GPIO_AF_PP | GPIO_50MHZ);
    // RX pulled up: on a unit with no bridge (HDS242S) a floating line would read noise as bytes, XOFF included
    gpio_config(GPIOA, GPIO_PIN_10, GPIO_IN_PULLUP);
    uart_dma_start();  // also DMA0's clock
    uart_dma_set_ctl(uart_scpi_flow_ctl);  // XON and XOFF from the bridge
    uart_dma_set_room(uart_scpi_rx_room);  // a batch of queries waits in the ring, not dropped (-363)
    DMA_CHCTL(DMA0, TX_CH) = 0;
    DMA_CHPADDR(DMA0, TX_CH) = (uint32_t)(uintptr_t)&USART_DATA(USART0);
    USART_CTL2(USART0) |= USART_CTL2_DENT;  // requests reach the channel only while it is enabled
    NVIC_SetPriority(USART0_IRQn, IRQ_PRIO);
    NVIC_EnableIRQ(USART0_IRQn);
}
