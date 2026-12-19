// The composite device of the main image (usb_comp.c, which replaces usb.c there; same usb.h interface)
#ifndef USB_COMP_H
#define USB_COMP_H

#include "usb_files.h"

// Before usb_init(): the drive's files, the line buffers and the shared reply buffer (uart_scpi_reply_buf())
void usb_composite_files(const struct usbfs_cfg *cfg);

#endif
