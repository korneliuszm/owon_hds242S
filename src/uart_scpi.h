// SCPI over USART0 (the BLE bridge on the internal header), hardware-free: bytes come from the DMA ring (uart_rx.c)
// into line_rx.c's ring, run in the main loop through scpi_execute() like USB's, and the reply goes out
// through a small TX ring that DMA sends in chunks (uart_link.c). docs/scpi.md "Over BLE (USART0)".
#ifndef UART_SCPI_H
#define UART_SCPI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "uart_baud.h"

#define UART_SCPI_REPLY_CAP 512U  // as USB's reply buffer: what fits is answered in place, the rest by pointer
// A streamed reply (scpi_out_t.more) gets its next piece when this much of the last is unsent, so the read is done before the TX ring
// runs dry. The rest is kept in front of the piece: it must fit the callers' buffers, asserted where each is sized (scrpng.h
// SCRPNG_RESERVE_MAX in uart_scpi.c, shots_scpi.c's block, the record buffer's 64 spare bytes in zoyi_scpi.c: WAV:FRAM?'s
// second channel is a whole record behind it, 192 sent it short, 2026-12-03); USB's refill keeps under 64.
#define UART_REFILL_AT 56U
#define UART_TX_RING 1024U       // power of two: 6.8 ms of 1.5 Mbaud; a longer main-loop pass gaps a reply, which costs nothing

// The one reply buffer of the USB links, the USART0 link and the USB drive's sector (UART_SCPI_REPLY_CAP bytes): they take
// turns, so a reply or a transfer never overlaps another (RAM has no room for three)
char *uart_scpi_reply_buf(void);

// Called with each byte uart_link_poll() takes from the DMA ring (main context)
void uart_scpi_rx(char c, bool error);
bool uart_scpi_rx_room(void);  // a line can still be queued (uart_dma_set_room)  // a received byte (error: one before it was lost)

// Flow control from the bridge (uart_flow.h): the main loop's clock before each pass, and the XON or XOFF bytes the receive
// path takes out of the stream. While the bridge says XOFF no new chunk starts.
void uart_scpi_flow_tick(uint32_t now_ms, struct uart_stats *st);
void uart_scpi_flow_ctl(uint8_t c, struct uart_stats *st);

// Interrupt context
size_t uart_scpi_tx_peek(const uint8_t **p, size_t max);  // the next bytes to send, contiguous; 0 when none or paused
void uart_scpi_tx_done(size_t n);                         // n of them are out: their room is free again
bool uart_scpi_tx_pop(uint8_t *c);                        // one byte through the two above (host tests)

// Main context. buffer_free: nothing else is using the record buffer (no USB reply is going out): a line
// runs only then, one reply at a time. Lines are taken in order; "LOG?" and ":SYSTem:LOADer" are handled here.
void uart_scpi_poll(bool buffer_free);
// A reply is being produced or its last bytes are still queued: the record buffer, the USB side and flash
// writes wait (usb_poll isn't run meanwhile, so a long reply holds USB off).
bool uart_scpi_busy(void);
// A reply is still being read out of the record or reply buffer (not merely queued in the TX ring, which holds copies): what a
// query that fills those buffers must wait for. A line that follows another at once finds this false (review L1).
bool uart_scpi_replying(void);
uint32_t uart_scpi_lines(void);         // lines received so far (activity for auto-off)
// A BLE host sent a line in the last UART_SCPI_HOST_MS (the title bar's BLE); the bridge's own clock sync
// (":SYST:CLOC:SYNC? ", sent with no host connected) does not count
#define UART_SCPI_HOST_MS 10000U
bool uart_scpi_host_recent(uint32_t now_ms);
bool uart_scpi_take_loader_request(void);  // ":SYSTem:LOADer\n" received: true once; no reply is sent

// uart_link.c (or a host test): the USART's pins, interrupt and TX start. Call it early: the bridge deep-sleeps
// after 1 s of PA9 low.
void uart_link_init(void);
void uart_link_stop_tx(void);  // before a jump into the loader: the last byte out, the transmit DMA off
void uart_link_poll(void);                         // every main-loop pass: what the DMA has received goes to uart_scpi_rx
const struct uart_stats *uart_link_stats(void);    // the receive counters (:SYSTem:UART:BAUD?)
void uart_scpi_kick(void);

// Binary replies (an IEEE or length-prefixed block, anything with an ext part, a control character other than
// CR, LF and TAB) go out as one line "B64 <base64 of the bytes USB would send>\r\n", which the bridge decodes for
// its host: the bridge's line-end decisions need every reply to be lines. Everything else is text ending in "\r\n".
bool uart_scpi_is_binary(const char *buf, size_t len, bool ext, bool raw);

#endif
