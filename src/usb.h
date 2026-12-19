// USB full-speed device on the USBD peripheral (PA11/PA12): one vendor interface with bulk OUT 0x01 and bulk
// IN 0x81, 64 bytes, as stock's SCPI link (Tools-Bench hds25s/docs/protocol.md). Lines go to scpi.c.
#ifndef USB_H
#define USB_H

#include <stdbool.h>
#include <stdint.h>

#define USB_VID 0x1209U  // pid.codes test range: not Owon's 5345:1234, not the owner's USBGPIB 0x0001, never OpenOSC's
#define USB_PID 0x0002U  // loader and main image share both (one WebUSB grant)

// USB clock: CK_PLL / 2.5 = 48 MHz. Needs PLL = 120 MHz as system clock (bootloader's setup); false otherwise.
bool usb_clock_init(void);

// Clocks, peripheral, IRQ 20 and the D+ pull-up (PB1). Returns false (USB left off) if the clock check fails.
// Call once after board_tick_start() and scpi_init(); attaches about 20 ms later, from usb_poll().
bool usb_init(void);

// From the main loop: runs received SCPI lines and starts their replies. Never waits on the bus.
void usb_poll(void);

bool usb_detach(void);      // pull-up off, peripheral reset: the host sees the device leave; false if never started
bool usb_configured(void);  // the host has set configuration 1 (composite: and sends frames)
bool usb_tx_busy(void);     // a reply is still going out (keep data passed to scpi_out_block() until false)
const char *usb_serial(void);  // 24 hex digits of the MCU unique ID, also the iSerial string

void USBD_LP_CAN0_RX0_IRQHandler(void);

#endif
