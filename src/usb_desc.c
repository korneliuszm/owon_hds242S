#include "usb_desc.h"

#include "usb.h"

#define LO(x) ((x) & 0xFF)
#define HI(x) ((x) >> 8)
#define U16(x) LO(x), HI(x)

// USB 2.01 (a BOS descriptor), miscellaneous class with an interface association: Windows binds the CDC pair by it
const uint8_t usbd_device_desc[18] = {
    18, 1, U16(0x0201), 0xEF, 0x02, 0x01, USBD_MPS0, U16(USB_VID), U16(USB_PID), U16(0x0200), 1, 2, 3, 1,
};

// Interface 0 is the vendor SCPI link exactly as in usb.c (the same endpoints and sizes: Tools-Bench opens (0, 0))
const uint8_t usbd_config_desc[121] = {
    9, 2, U16(121), USBD_IF_COUNT, 1, 0, 0x80, 50,  // bus-powered, 100 mA, as stock
    // 0: vendor SCPI
    9, 4, USBD_IF_VENDOR, 0, 2, 0xFF, 0, 0, 0,
    7, 5, 0x80 | USBD_EP_VENDOR, 2, U16(USBD_MPS_VENDOR_IN), 0,
    7, 5, USBD_EP_VENDOR, 2, U16(USBD_MPS_VENDOR_OUT), 0,
    // 1: mass storage, SCSI transparent command set, bulk-only transport
    9, 4, USBD_IF_MSC, 0, 2, 0x08, 0x06, 0x50, 0,
    7, 5, 0x80 | USBD_EP_MSC, 2, U16(USBD_MPS_MSC_IN), 0,
    7, 5, USBD_EP_MSC, 2, U16(USBD_MPS_MSC_OUT), 0,
    // 2 + 3: CDC-ACM (no AT protocol, so no modem manager probes it)
    8, 11, USBD_IF_CDC_COMM, 2, 0x02, 0x02, 0x00, 0,
    9, 4, USBD_IF_CDC_COMM, 0, 1, 0x02, 0x02, 0x00, 0,
    5, 0x24, 0x00, U16(0x0110),                             // header, CDC 1.10
    5, 0x24, 0x01, 0x00, USBD_IF_CDC_DATA,                  // call management: none, data interface
    4, 0x24, 0x02, 0x02,                                    // ACM: line coding and state requests
    5, 0x24, 0x06, USBD_IF_CDC_COMM, USBD_IF_CDC_DATA,      // union
    7, 5, 0x80 | USBD_EP_NOTIFY, 3, U16(USBD_MPS_NOTIFY), 16,
    9, 4, USBD_IF_CDC_DATA, 0, 2, 0x0A, 0x00, 0x00, 0,
    7, 5, 0x80 | USBD_EP_CDC, 2, U16(USBD_MPS_CDC_IN), 0,
    7, 5, USBD_EP_CDC, 2, U16(USBD_MPS_CDC_OUT), 0,
};

// Platform capability for MS OS 2.0 (UUID D8DD60DF-4589-4CC7-9CD2-659D9E648A9F), Windows 8.1 and later
const uint8_t usbd_bos_desc[33] = {
    5, 0x0F, U16(33), 1,
    28, 0x10, 0x05, 0,
    0xDF, 0x60, 0xDD, 0xD8, 0x89, 0x45, 0xC7, 0x4C, 0x9C, 0xD2, 0x65, 0x9D, 0x9E, 0x64, 0x8A, 0x9F,
    0x00, 0x00, 0x03, 0x06,  // Windows 8.1
    U16(178), USBD_MS_VENDOR_CODE, 0,
};

// Set header, then a configuration subset and a function subset for interface 0: compatible ID WINUSB and the
// DeviceInterfaceGUIDs property libusb needs. The other functions keep their class drivers.
#define W(c) (c), 0
const uint8_t usbd_msos_desc[178] = {
    U16(10), U16(0x0000), 0x00, 0x00, 0x03, 0x06, U16(178),
    U16(8), U16(0x0001), 0, 0, U16(168),
    U16(8), U16(0x0002), USBD_IF_VENDOR, 0, U16(160),
    U16(20), U16(0x0003), 'W', 'I', 'N', 'U', 'S', 'B', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    U16(132), U16(0x0004), U16(7), U16(42),
    W('D'), W('e'), W('v'), W('i'), W('c'), W('e'), W('I'), W('n'), W('t'), W('e'), W('r'), W('f'), W('a'), W('c'), W('e'),
    W('G'), W('U'), W('I'), W('D'), W('s'), W(0),
    U16(80),
    W('{'), W('b'), W('e'), W('3'), W('2'), W('d'), W('a'), W('b'), W('6'), W('-'), W('f'), W('0'), W('5'), W('a'), W('-'),
    W('4'), W('4'), W('b'), W('6'), W('-'), W('9'), W('8'), W('8'), W('4'), W('-'), W('c'), W('c'), W('6'), W('5'), W('8'),
    W('3'), W('d'), W('d'), W('b'), W('5'), W('1'), W('4'), W('}'), W(0), W(0),
};
