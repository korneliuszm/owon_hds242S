// USART0 reception by DMA (uart_dma.c): call uart_dma_start() once the USART is set up, uart_dma_poll() every main-loop pass.
#ifndef UART_DMA_H
#define UART_DMA_H

#include "uart_rx.h"

void uart_dma_start(void);
uint32_t uart_dma_poll(uart_rx_sink sink);  // bytes delivered to sink
struct uart_stats *uart_dma_stats(void);
void uart_dma_set_ctl(uart_rx_ctl ctl);
#ifndef FLASH_FOR_LOADER
void uart_dma_set_room(uart_rx_room room);  // the line queue's room: what it can't take yet stays in the ring (main image)
#endif  // where XON and XOFF bytes go (the main image); none: dropped (the loader)

#endif
