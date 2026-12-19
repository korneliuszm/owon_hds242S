// Descriptors and the endpoint plan of the main image's composite USB device (usb_comp.c; the loaders keep usb.c's single
// vendor interface). Hardware-free: tests/test_usb_desc.c parses them. Why this plan: docs/internals.md "Composite USB".
#ifndef USB_DESC_H
#define USB_DESC_H

#include <stddef.h>
#include <stdint.h>

// Interfaces: 0 vendor SCPI (as always), 1 mass storage, 2 + 3 CDC-ACM (IAD)
#define USBD_IF_VENDOR 0
#define USBD_IF_MSC 1
#define USBD_IF_CDC_COMM 2
#define USBD_IF_CDC_DATA 3
#define USBD_IF_COUNT 4

// Endpoint numbers (USBD register index and address)
#define USBD_EP_VENDOR 1  // 0x81 IN, 0x01 OUT, bulk 64 / 64 as before
#define USBD_EP_MSC 2     // 0x82 IN 64, 0x02 OUT 32
#define USBD_EP_CDC 3     // 0x83 IN 64, 0x03 OUT 32
#define USBD_EP_NOTIFY 4  // 0x84 IN, interrupt, 8 bytes (CDC notifications, never used)
#define USBD_EP_COUNT 5

// Max packet sizes: the packet memory is 512 bytes shared with CAN (GD32F30x User Manual 24.6.1), so the two new OUT
// endpoints carry 32 (a CBW is 31 bytes, a SCPI line arrives in packets) and every IN endpoint 64
#define USBD_MPS0 64U
#define USBD_MPS_VENDOR_IN 64U
#define USBD_MPS_VENDOR_OUT 64U
#define USBD_MPS_MSC_IN 64U
#define USBD_MPS_MSC_OUT 32U
#define USBD_MPS_CDC_IN 64U
#define USBD_MPS_CDC_OUT 32U
#define USBD_MPS_NOTIFY 8U

// Packet memory map (logical byte addresses): the buffer descriptor table (8 bytes an endpoint), then the buffers
#define PMA_SIZE 512U
#define PMA_BT_END (8U * USBD_EP_COUNT)
#define PMA_EP0_RX PMA_BT_END
#define PMA_EP0_TX (PMA_EP0_RX + USBD_MPS0)
#define PMA_VENDOR_RX (PMA_EP0_TX + USBD_MPS0)
#define PMA_VENDOR_TX (PMA_VENDOR_RX + USBD_MPS_VENDOR_OUT)
#define PMA_MSC_RX (PMA_VENDOR_TX + USBD_MPS_VENDOR_IN)
#define PMA_MSC_TX (PMA_MSC_RX + USBD_MPS_MSC_OUT)
#define PMA_CDC_RX (PMA_MSC_TX + USBD_MPS_MSC_IN)
#define PMA_CDC_TX (PMA_CDC_RX + USBD_MPS_CDC_OUT)
#define PMA_NOTIFY_TX (PMA_CDC_TX + USBD_MPS_CDC_IN)
#define PMA_END (PMA_NOTIFY_TX + USBD_MPS_NOTIFY)
_Static_assert(PMA_END <= PMA_SIZE, "the endpoints fit the 512-byte packet memory");

#define USBD_MS_VENDOR_CODE 0x4DU  // bRequest of the MS OS 2.0 descriptor set request (bMS_VendorCode)
#define USBD_MS_DESC_INDEX 0x0007U  // its wIndex

extern const uint8_t usbd_device_desc[18];
extern const uint8_t usbd_config_desc[121];
extern const uint8_t usbd_bos_desc[33];
extern const uint8_t usbd_msos_desc[178];  // WinUSB on the vendor interface (function subset of interface 0)

#endif
