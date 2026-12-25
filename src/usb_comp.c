// The main image's USB device: vendor SCPI (as usb.c, which the loaders keep), a read-only drive and a CDC serial port with
// the same SCPI, on our own register-level stack (no GD USBD library). Enumeration and packets run in IRQ 20; SCPI lines,
// the drive's commands and the files run in usb_poll(). Endpoint plan and why: usb_desc.h, docs/internals.md "Composite USB".
#include <stddef.h>
#include <string.h>

#include "board.h"
#include "hot.h"
#include "hw.h"
#include "msc.h"
#include "reply_rd.h"
#include "scpi.h"
#include "scpi_chan.h"
#include "uart_scpi.h"
#include "usb.h"
#include "usb_comp.h"
#include "usb_desc.h"
#include "usb_files.h"

// USBD registers (GD32F30x User Manual Rev 3.4, 24.7)
#define UREG(off) (*(volatile uint32_t *)(USBD_BASE + (off)))
#define U_EPCS(n) UREG(4U * (n))
#define U_CTL UREG(0x40U)
#define U_INTF UREG(0x44U)
#define U_STAT UREG(0x48U)  // FN (bits 0-10): the last start-of-frame number
#define U_DADDR UREG(0x4CU)
#define U_BADDR UREG(0x50U)
#define CTL_STIE (1U << 15)
#define CTL_RSTIE (1U << 10)
#define CTL_SETRST (1U << 0)
#define INTF_STIF (1U << 15)
#define INTF_RSTIF (1U << 10)
#define INTF_OTHERS 0x7B80U  // every clear-only flag except reset
#define DADDR_USBEN (1U << 7)

#define EP_STRX 0x8000U
#define EP_RXDTG 0x4000U
#define EP_RXSTAT 0x3000U
#define EP_SETUP 0x0800U
#define EP_STTX 0x0080U
#define EP_TXDTG 0x0040U
#define EP_TXSTAT 0x0030U
#define EP_KEEP 0x070FU  // type, kind and address: plain read/write bits
#define EP_BULK 0x0000U
#define EP_CONTROL 0x0200U
#define EP_INTERRUPT 0x0600U
enum { ST_DISABLED = 0, ST_STALL = 1, ST_NAK = 2, ST_VALID = 3 };

// Packet memory: 16-bit words on a 32-bit stride; the table and the buffers are placed in usb_desc.h
#define PMA ((volatile uint32_t *)USBD_RAM_BASE)
#define BT(ep, k) PMA[(ep) * 4U + (k)]  // k: 0 tx addr, 1 tx count, 2 rx addr, 3 rx count
#define RXCNT_64 0x8400U  // 32-byte blocks, two of them
#define RXCNT_32 0x4000U  // 2-byte blocks, sixteen of them
#define MPS 64U           // every IN endpoint

#define PULLUP_PORT GPIOB  // PB1: stock drives it high around init and low after (likely low = attached)
#define PULLUP_PIN GPIO_PIN_1
#define ATTACH_DELAY_MS 20U
#define CDC_TX_STUCK_MS 1000U  // a serial port nobody reads must not hold the one reply buffer for ever

static const char *const strings[] = {"FreeHDS", "FreeHDS"};  // one name for every model (owner, 2026-12-21)
static char serial[25];

// --- state -----------------------------------------------------------------------------------------------------

struct hwchan {
    struct scpi_chan c;  // first: the channel callbacks cast back
    uint8_t ep;
    uint16_t rx_pma, tx_pma, rxcnt;
    bool halted_out;
};

static uint8_t vendor_rx[SCPI_LINE_MAX + USBD_MPS_VENDOR_OUT], cdc_rx[SCPI_LINE_MAX + USBD_MPS_CDC_OUT];
static struct hwchan vendor = {.ep = USBD_EP_VENDOR, .rx_pma = PMA_VENDOR_RX, .tx_pma = PMA_VENDOR_TX, .rxcnt = RXCNT_64};
static struct hwchan cdc = {.ep = USBD_EP_CDC, .rx_pma = PMA_CDC_RX, .tx_pma = PMA_CDC_TX, .rxcnt = RXCNT_32};
static struct scpi_chan *const chans[2] = {&vendor.c, &cdc.c};
static unsigned chan_rr;

static uint8_t ctl_buf[2 + 2 * 32];  // replies built on the fly (strings, status)
static const uint8_t *ctl_p;
static size_t ctl_left;
static bool ctl_zlp, ctl_out;  // ctl_out: the data stage of SET_LINE_CODING is expected
static uint8_t pending_addr;
static uint8_t config;
static uint8_t line_coding[7] = {0x00, 0xC2, 0x01, 0x00, 0x00, 0x00, 0x08};  // 115200 8N1: the SCPI link has no rate

static volatile bool configured, need_flush;
static bool started, attached;
static uint32_t attach_at;

static scpi_out_t out;  // its buffer is the one the USART0 link and the drive share (a reply, a sector: one at a time)
static struct reply_rd rd;  // the reply being sent; its producer (out.more) while a binary part streams
static volatile bool tx_busy;
static bool tx_last_full;
static struct hwchan *tx_ch;
static uint32_t tx_t;
static volatile bool need_more;  // the IRQ paused the reply: stream_refill() gets the next piece

static bool msc_out_armed, msc_in_active, msc_in_stalled, msc_out_stalled;

// --- helpers ---------------------------------------------------------------------------------------------------

static void pma_write(uint32_t addr, const uint8_t *src, size_t n) {
    volatile uint32_t *w = &PMA[addr / 2U];
    for (size_t i = 0; i < n; i += 2) {
        uint32_t v = src[i];
        if (i + 1 < n) v |= (uint32_t)src[i + 1] << 8;
        *w++ = v;
    }
}

static void pma_read(uint32_t addr, uint8_t *dst, size_t n) {
    volatile uint32_t *w = &PMA[addr / 2U];
    for (size_t i = 0; i < n; i += 2) {
        uint32_t v = *w++;
        dst[i] = (uint8_t)v;
        if (i + 1 < n) dst[i + 1] = (uint8_t)(v >> 8);
    }
}

// Status and data-toggle bits flip when written 1; the transfer flags clear when written 0.
static void ep_tx_stat(uint32_t n, uint32_t st) {
    uint32_t v = U_EPCS(n);
    U_EPCS(n) = ((v & (EP_KEEP | EP_TXSTAT)) ^ (st << 4)) | EP_STRX | EP_STTX;
}

static void ep_rx_stat(uint32_t n, uint32_t st) {
    uint32_t v = U_EPCS(n);
    U_EPCS(n) = ((v & (EP_KEEP | EP_RXSTAT)) ^ (st << 12)) | EP_STRX | EP_STTX;
}

static void ep_clear_rx(uint32_t n) { U_EPCS(n) = (U_EPCS(n) & EP_KEEP) | EP_STTX; }
static void ep_clear_tx(uint32_t n) { U_EPCS(n) = (U_EPCS(n) & EP_KEEP) | EP_STRX; }

// Type and address, both states, data toggles back to DATA0.
static void ep_setup(uint32_t n, uint32_t type, uint32_t tx, uint32_t rx) {
    uint32_t v = U_EPCS(n), want = (tx << 4) | (rx << 12);
    U_EPCS(n) = type | n | EP_STRX | EP_STTX | ((v ^ want) & (EP_TXSTAT | EP_RXSTAT | EP_TXDTG | EP_RXDTG));
}

static void ep_dtg_reset(uint32_t n, uint32_t mask) {  // mask: EP_TXDTG or EP_RXDTG
    U_EPCS(n) = (U_EPCS(n) & (EP_KEEP | mask)) | EP_STRX | EP_STTX;
}

static void arm_chan(struct hwchan *h) {
    BT(h->ep, 3) = h->rxcnt;
    ep_rx_stat(h->ep, ST_VALID);
}

static uint32_t irq_lock(void) {
    uint32_t m = __get_PRIMASK();
    __disable_irq();
    return m;
}

static void irq_unlock(uint32_t m) { __set_PRIMASK(m); }

const char *usb_serial(void) {
    if (!serial[0]) {
        static const char hex[] = "0123456789ABCDEF";
        const volatile uint32_t *uid = (const volatile uint32_t *)0x1FFFF7E8U;  // 96-bit unique ID
        for (int w = 0; w < 3; w++) {
            uint32_t v = uid[w];
            for (int i = 0; i < 8; i++) serial[w * 8 + i] = hex[(v >> (28 - 4 * i)) & 0xFU];
        }
    }
    return serial;
}

// --- bulk IN of the SCPI links (replies) ------------------------------------------------------------------------

static void tx_load(void) {  // IRQ context, or main with interrupts off
    if (reply_rd_low(&rd, MPS)) {  // a short packet would end the host's read: wait for more data instead
        need_more = true;
        return;
    }
    uint8_t pkt[MPS];
    size_t n = reply_rd_take(&rd, pkt, MPS);
    if (n == 0 && !tx_last_full) {  // done; a reply ending on a full packet got its zero-length one
        tx_busy = false;
        return;
    }
    pma_write(tx_ch->tx_pma, pkt, n);
    BT(tx_ch->ep, 1) = n;
    tx_last_full = n == MPS;
    tx_t = board_millis();
    ep_tx_stat(tx_ch->ep, ST_VALID);
}

static void tx_start(struct hwchan *h) {
    uint32_t m = irq_lock();
    if (configured) {
        tx_ch = h;
        reply_rd_start(&rd, &out);
        tx_last_full = false;
        need_more = false;
        tx_busy = true;
        tx_t = board_millis();
        tx_load();
    }
    irq_unlock(m);
}

// Main context: the producer moves the unsent rest of the binary part (under one packet) to its buffer's start and adds
// the next piece, with interrupts on; the reader takes it with them off.
static void stream_refill(void) {
    need_more = false;
    const uint8_t *next;
    size_t n = reply_rd_fetch(&rd, &next);
    uint32_t m = irq_lock();
    if (tx_busy) {  // else a reset dropped the reply meanwhile: usb_poll tells the producer
        reply_rd_apply(&rd, n, next);
        tx_load();
    }
    irq_unlock(m);
}

// --- the drive's endpoints -----------------------------------------------------------------------------------------

// Interrupt context, or main with interrupts off: halts the drive's transport asks for (only an idle pipe: a stalled IN
// would throw the last packet away), the next IN packet, the OUT endpoint armed for a command block
static void msc_service(void) {
    if (!configured) return;
    if (msc_halt_in() && !msc_in_stalled && !msc_in_active) {
        ep_tx_stat(USBD_EP_MSC, ST_STALL);
        msc_in_stalled = true;
    }
    if (msc_halt_out() && !msc_out_stalled && !msc_out_armed) {
        ep_rx_stat(USBD_EP_MSC, ST_STALL);
        msc_out_stalled = true;
    }
    if (!msc_in_active && !msc_in_stalled) {
        uint8_t pkt[MPS];
        int n = msc_in(pkt);
        if (n >= 0) {
            pma_write(PMA_MSC_TX, pkt, (size_t)n);
            BT(USBD_EP_MSC, 1) = (uint32_t)n;
            ep_tx_stat(USBD_EP_MSC, ST_VALID);
            msc_in_active = true;
        }
    }
    if (!msc_out_armed && !msc_out_stalled && msc_wants_out()) {
        BT(USBD_EP_MSC, 3) = RXCNT_32;
        ep_rx_stat(USBD_EP_MSC, ST_VALID);
        msc_out_armed = true;
    }
}

static void msc_event(void) {
    uint32_t v = U_EPCS(USBD_EP_MSC);
    if (v & EP_STRX) {
        ep_clear_rx(USBD_EP_MSC);
        uint8_t pkt[USBD_MPS_MSC_OUT];
        unsigned n = BT(USBD_EP_MSC, 3) & 0x3FFU;
        if (n > sizeof pkt) n = sizeof pkt;
        pma_read(PMA_MSC_RX, pkt, n);
        msc_out_armed = false;
        if (configured) msc_out(pkt, n);
    }
    if (v & EP_STTX) {
        ep_clear_tx(USBD_EP_MSC);
        msc_in_active = false;
    }
    msc_service();
}

static void msc_endpoints_reset(void) {
    msc_out_armed = msc_in_active = msc_in_stalled = msc_out_stalled = false;
}

// --- control endpoint ------------------------------------------------------------------------------------------

static void ctl_next(void) {
    size_t n = ctl_left < MPS ? ctl_left : MPS;
    if (n) pma_write(PMA_EP0_TX, ctl_p, n);
    BT(0, 1) = n;
    ctl_p += n;
    ctl_left -= n;
    ep_tx_stat(0, ST_VALID);
}

static void ctl_send(const uint8_t *data, size_t len, uint16_t wlength) {
    size_t n = len < wlength ? len : wlength;
    ctl_p = data;
    ctl_left = n;
    ctl_zlp = n > 0 && n < wlength && n % MPS == 0;  // a short transfer ending on a full packet
    ctl_next();
}

static void ctl_stall(void) {
    ep_tx_stat(0, ST_STALL);
    ep_rx_stat(0, ST_STALL);
}

// Everything the host's configuration resets: the endpoints, the links' buffers, the drive
static void configure(bool on) {
    ep_setup(USBD_EP_VENDOR, EP_BULK, on ? ST_NAK : ST_DISABLED, on ? ST_NAK : ST_DISABLED);
    ep_setup(USBD_EP_MSC, EP_BULK, on ? ST_NAK : ST_DISABLED, on ? ST_NAK : ST_DISABLED);
    ep_setup(USBD_EP_CDC, EP_BULK, on ? ST_NAK : ST_DISABLED, on ? ST_NAK : ST_DISABLED);
    ep_setup(USBD_EP_NOTIFY, EP_INTERRUPT, on ? ST_NAK : ST_DISABLED, ST_DISABLED);
    configured = on;
    vendor.halted_out = cdc.halted_out = false;
    tx_busy = false;
    need_more = false;
    msc_endpoints_reset();
    msc_reset();
    usbfs_reset();
    need_flush = true;  // usb_poll empties the line buffers and arms the OUT endpoints
}

static bool get_descriptor(uint16_t wvalue, uint16_t wlength) {
    uint8_t type = (uint8_t)(wvalue >> 8), idx = (uint8_t)wvalue;
    if (type == 1) {
        ctl_send(usbd_device_desc, sizeof usbd_device_desc, wlength);
    } else if (type == 2 && idx == 0) {
        ctl_send(usbd_config_desc, sizeof usbd_config_desc, wlength);
    } else if (type == 0x0F) {
        ctl_send(usbd_bos_desc, sizeof usbd_bos_desc, wlength);
    } else if (type == 3 && idx <= 3) {
        size_t n = 0;
        if (idx == 0) {
            ctl_buf[2] = 0x09;  // English (US)
            ctl_buf[3] = 0x04;
            n = 1;
        } else {
            const char *s = idx == 3 ? usb_serial() : strings[idx - 1];
            for (; s[n] && n < 32; n++) {
                ctl_buf[2 + 2 * n] = (uint8_t)s[n];
                ctl_buf[3 + 2 * n] = 0;
            }
        }
        ctl_buf[0] = (uint8_t)(2 + 2 * n);
        ctl_buf[1] = 3;
        ctl_send(ctl_buf, ctl_buf[0], wlength);
    } else {
        return false;  // device qualifier (full-speed only) and anything else
    }
    return true;
}

// Halt state of the data endpoints; false for an address that is not one
static bool ep_halt(uint16_t ep, bool halt) {
    uint8_t n = ep & 0x0F;
    bool in = ep & 0x80U;
    if (n == 0) return true;
    if (n == USBD_EP_NOTIFY) {
        if (!in) return false;
        if (halt) ep_tx_stat(n, ST_STALL);
        else {
            ep_dtg_reset(n, EP_TXDTG);
            ep_tx_stat(n, ST_NAK);
        }
        return true;
    }
    if (n == USBD_EP_MSC) {
        uint32_t m = irq_lock();
        if (in) {
            if (halt) {
                ep_tx_stat(n, ST_STALL);
                msc_in_stalled = true;
            } else {
                ep_dtg_reset(n, EP_TXDTG);
                ep_tx_stat(n, ST_NAK);
                msc_in_stalled = false;
                msc_halt_cleared(true);
            }
        } else if (halt) {
            ep_rx_stat(n, ST_STALL);
            msc_out_stalled = true;
        } else {
            ep_dtg_reset(n, EP_RXDTG);
            ep_rx_stat(n, ST_NAK);
            msc_out_stalled = msc_out_armed = false;
            msc_halt_cleared(false);
        }
        msc_service();
        irq_unlock(m);
        return true;
    }
    struct hwchan *h = n == USBD_EP_VENDOR ? &vendor : n == USBD_EP_CDC ? &cdc : NULL;
    if (!h) return false;
    if (in) {
        if (halt) {
            ep_tx_stat(n, ST_STALL);
        } else {
            ep_dtg_reset(n, EP_TXDTG);
            ep_tx_stat(n, ST_NAK);
        }
        if (tx_ch == h) tx_busy = false;
    } else {
        h->halted_out = halt;
        if (halt) {
            ep_rx_stat(n, ST_STALL);
        } else {
            ep_dtg_reset(n, EP_RXDTG);
            if (!h->c.ready && !need_flush) arm_chan(h);
            else ep_rx_stat(n, ST_NAK);
        }
    }
    return true;
}

static bool ep_is_halted(uint16_t ep) {
    uint32_t v = U_EPCS(ep & 0x0FU);
    return (ep & 0x80U) ? ((v & EP_TXSTAT) >> 4) == ST_STALL : ((v & EP_RXSTAT) >> 12) == ST_STALL;
}

static bool ep_exists(uint16_t ep) {
    uint8_t n = ep & 0x0F, in = (ep & 0x80U) != 0;
    return n >= 1 && n < USBD_EP_COUNT && (n == USBD_EP_NOTIFY ? in : true);
}

// Class requests of the interfaces. Returns false to stall.
static bool class_request(uint8_t rt, uint8_t req, uint16_t wvalue, uint16_t windex, uint16_t wlength) {
    (void)wvalue;
    if ((rt & 0x1FU) != 1) return false;  // interface recipient only
    if (windex == USBD_IF_MSC) {
        if (req == 0xFE && (rt & 0x80U)) {  // GET MAX LUN
            ctl_buf[0] = 0;
            ctl_send(ctl_buf, 1, wlength);
            return true;
        }
        if (req == 0xFF && !(rt & 0x80U)) {  // bulk-only mass storage reset: the pipes are cleared by the host next
            uint32_t m = irq_lock();
            msc_reset();
            msc_out_armed = false;
            irq_unlock(m);
            ctl_send(NULL, 0, 0);
            return true;
        }
        return false;
    }
    if (windex == USBD_IF_CDC_COMM) {
        if (req == 0x20 && !(rt & 0x80U) && wlength == sizeof line_coding) {  // SET_LINE_CODING: the data stage follows
            ctl_out = true;
            return true;
        }
        if (req == 0x21 && (rt & 0x80U)) {  // GET_LINE_CODING
            ctl_send(line_coding, sizeof line_coding, wlength);
            return true;
        }
        if ((req == 0x22 || req == 0x23) && !(rt & 0x80U)) {  // SET_CONTROL_LINE_STATE, SEND_BREAK: nothing to do
            ctl_send(NULL, 0, 0);
            return true;
        }
    }
    return false;
}

static void handle_setup(const uint8_t *s) {
    uint8_t rt = s[0], req = s[1];
    uint16_t wvalue = (uint16_t)(s[2] | s[3] << 8), windex = (uint16_t)(s[4] | s[5] << 8);
    uint16_t wlength = (uint16_t)(s[6] | s[7] << 8);
    uint8_t recip = rt & 0x1FU;
    bool ok = true;
    ctl_left = 0;
    ctl_zlp = false;
    ctl_out = false;
    if ((rt & 0x60U) == 0x20U) {  // class requests
        ok = class_request(rt, req, wvalue, windex, wlength);
    } else if ((rt & 0x60U) == 0x40U) {  // vendor: the MS OS 2.0 descriptor set, Windows only
        if (rt == 0xC0 && req == USBD_MS_VENDOR_CODE && windex == USBD_MS_DESC_INDEX) ctl_send(usbd_msos_desc, sizeof usbd_msos_desc, wlength);
        else ok = false;
    } else if (req == 0) {  // GET_STATUS
        ctl_buf[0] = ctl_buf[1] = 0;
        if (recip == 2) {
            ok = ep_exists(windex);
            if (ok) ctl_buf[0] = ep_is_halted(windex);
        }
        if (ok) ctl_send(ctl_buf, 2, wlength);
    } else if ((req == 1 || req == 3) && recip == 2 && wvalue == 0) {  // CLEAR/SET_FEATURE(ENDPOINT_HALT)
        ok = config && ep_exists(windex) && ep_halt(windex, req == 3);
        if (ok) ctl_send(NULL, 0, 0);
    } else if (req == 5 && recip == 0) {  // SET_ADDRESS: applied after the status stage
        pending_addr = (uint8_t)(wvalue & 0x7FU);
        ctl_send(NULL, 0, 0);
    } else if (req == 6) {
        ok = get_descriptor(wvalue, wlength);
    } else if (req == 8) {  // GET_CONFIGURATION
        ctl_buf[0] = config;
        ctl_send(ctl_buf, 1, wlength);
    } else if (req == 9 && wvalue <= 1) {  // SET_CONFIGURATION
        config = (uint8_t)wvalue;
        configure(config == 1);
        ctl_send(NULL, 0, 0);
    } else if (req == 10 && recip == 1 && config && windex < USBD_IF_COUNT) {  // GET_INTERFACE
        ctl_buf[0] = 0;
        ctl_send(ctl_buf, 1, wlength);
    } else if (req == 11 && recip == 1 && config && wvalue == 0 && windex < USBD_IF_COUNT) {  // SET_INTERFACE
        ctl_send(NULL, 0, 0);
    } else {
        ok = false;
    }
    if (ok) {
        BT(0, 3) = RXCNT_64;
        ep_rx_stat(0, ST_VALID);  // the data stage of an OUT request, the status OUT, or the next SETUP, which is always taken
    } else {
        ctl_out = false;
        ctl_stall();
    }
}

static void ep0_event(void) {
    uint32_t v = U_EPCS(0);
    if (v & EP_STTX) {
        ep_clear_tx(0);
        if (ctl_left > 0 || ctl_zlp) {
            if (ctl_left == 0) ctl_zlp = false;
            ctl_next();
        } else if (pending_addr) {
            U_DADDR = DADDR_USBEN | pending_addr;
            pending_addr = 0;
        }
    }
    if (v & EP_STRX) {
        if (v & EP_SETUP) {
            uint8_t s[8];
            pma_read(PMA_EP0_RX, s, sizeof s);
            ep_clear_rx(0);
            handle_setup(s);
        } else if (ctl_out) {  // the 7 bytes of SET_LINE_CODING, then the status stage
            unsigned n = BT(0, 3) & 0x3FFU;
            if (n == sizeof line_coding) pma_read(PMA_EP0_RX, line_coding, n);
            ctl_out = false;
            ep_clear_rx(0);
            ctl_send(NULL, 0, 0);
            BT(0, 3) = RXCNT_64;
            ep_rx_stat(0, ST_VALID);
        } else {  // status OUT of an IN transfer
            ep_clear_rx(0);
            BT(0, 3) = RXCNT_64;
            ep_rx_stat(0, ST_VALID);
        }
    }
}

// --- bulk OUT of the SCPI links (commands) ------------------------------------------------------------------------

static void chan_event(struct hwchan *h) {
    uint32_t v = U_EPCS(h->ep);
    if (v & EP_STRX) {
        ep_clear_rx(h->ep);
        if (configured && !need_flush && !h->c.ready) {
            uint8_t pkt[USBD_MPS_VENDOR_OUT];
            unsigned n = BT(h->ep, 3) & 0x3FFU;
            if (n > sizeof pkt) n = sizeof pkt;
            pma_read(h->rx_pma, pkt, n);
            if (chan_rx(&h->c, pkt, n)) arm_chan(h);  // else OUT stays NAK: the host waits until usb_poll has run the lines
        }
    }
    if (v & EP_STTX) {
        ep_clear_tx(h->ep);
        if (tx_busy && tx_ch == h) tx_load();
    }
}

static void bus_reset(void) {
    U_BADDR = 0;
    BT(0, 0) = PMA_EP0_TX;
    BT(0, 1) = 0;
    BT(0, 2) = PMA_EP0_RX;
    BT(0, 3) = RXCNT_64;
    BT(USBD_EP_VENDOR, 0) = PMA_VENDOR_TX;
    BT(USBD_EP_VENDOR, 1) = 0;
    BT(USBD_EP_VENDOR, 2) = PMA_VENDOR_RX;
    BT(USBD_EP_VENDOR, 3) = RXCNT_64;
    BT(USBD_EP_MSC, 0) = PMA_MSC_TX;
    BT(USBD_EP_MSC, 1) = 0;
    BT(USBD_EP_MSC, 2) = PMA_MSC_RX;
    BT(USBD_EP_MSC, 3) = RXCNT_32;
    BT(USBD_EP_CDC, 0) = PMA_CDC_TX;
    BT(USBD_EP_CDC, 1) = 0;
    BT(USBD_EP_CDC, 2) = PMA_CDC_RX;
    BT(USBD_EP_CDC, 3) = RXCNT_32;
    BT(USBD_EP_NOTIFY, 0) = PMA_NOTIFY_TX;
    BT(USBD_EP_NOTIFY, 1) = 0;
    BT(USBD_EP_NOTIFY, 2) = 0;
    BT(USBD_EP_NOTIFY, 3) = 0;
    ep_setup(0, EP_CONTROL, ST_NAK, ST_VALID);
    config = 0;
    pending_addr = 0;
    ctl_left = 0;
    ctl_out = false;
    configure(false);
    U_DADDR = DADDR_USBEN;
}

void USBD_LP_CAN0_RX0_IRQHandler(void) {
    if (U_INTF & INTF_RSTIF) {
        U_INTF = 0xFFFFU & ~INTF_RSTIF;
        bus_reset();
    }
    uint32_t f;
    while ((f = U_INTF) & INTF_STIF) {
        uint32_t ep = f & 0x0FU;
        if (ep == 0) {
            ep0_event();
        } else if (ep == USBD_EP_VENDOR) {
            chan_event(&vendor);
        } else if (ep == USBD_EP_CDC) {
            chan_event(&cdc);
        } else if (ep == USBD_EP_MSC) {
            msc_event();
        } else {
            U_EPCS(ep) = U_EPCS(ep) & EP_KEEP;  // the notification endpoint, or not ours: clear both flags
        }
    }
    U_INTF = 0xFFFFU & ~INTF_OTHERS;  // suspend, wakeup, SOF and errors: unused
}

// --- public ----------------------------------------------------------------------------------------------------

SLOW bool usb_clock_init(void) {
    if ((RCU_CFG0 & RCU_CFG0_SCSS) != RCU_SCSS_PLL || rcu_ck_sys() != 120000000U) return false;
    RCU_APB1EN &= ~RCU_APB1_USBD;  // the prescaler must not change under a running USBD clock
    RCU_CFG0 = (RCU_CFG0 & ~RCU_CFG0_USBDPSC) | RCU_USBDPSC_DIV2_5;  // 48 MHz from the 120 MHz PLL
    return true;
}

SLOW void usb_composite_files(const struct usbfs_cfg *cfg) {
    out.buf = uart_scpi_reply_buf();
    out.cap = UART_SCPI_REPLY_CAP;
    chan_init(&vendor.c, vendor_rx, sizeof vendor_rx, USBD_MPS_VENDOR_OUT);
    chan_init(&cdc.c, cdc_rx, sizeof cdc_rx, USBD_MPS_CDC_OUT);
    usbfs_init(cfg);
    msc_init(usbfs_ops(), (uint8_t *)uart_scpi_reply_buf());
}

SLOW bool usb_init(void) {
    usb_serial();
    RCU_APB2EN |= RCU_APB2_PB;
    gpio_set(PULLUP_PORT, PULLUP_PIN);  // detached until usb_poll attaches
    gpio_config(PULLUP_PORT, PULLUP_PIN, GPIO_OUT_PP | GPIO_2MHZ);
    if (!usb_clock_init()) return false;
    RCU_APB1EN |= RCU_APB1_USBD;
    RCU_APB1RST |= RCU_APB1_USBD;
    RCU_APB1RST &= ~RCU_APB1_USBD;
    U_CTL = CTL_SETRST;  // analog part on, still in reset; then wait tSTARTUP (about 1 us)
    for (volatile int i = 0; i < 200; i++) {
    }
    U_CTL = 0;
    U_INTF = 0;
    bus_reset();
    U_CTL = CTL_STIE | CTL_RSTIE;
    NVIC_SetPriority(USBD_LP_CAN0_RX0_IRQn, IRQ_PRIO);
    NVIC_EnableIRQ(USBD_LP_CAN0_RX0_IRQn);
    attach_at = board_millis() + ATTACH_DELAY_MS;
    attached = false;
    started = true;
    return true;
}

SLOW bool usb_detach(void) {
    if (!started) return false;
    NVIC_DisableIRQ(USBD_LP_CAN0_RX0_IRQn);
    gpio_set(PULLUP_PORT, PULLUP_PIN);
    RCU_APB1RST |= RCU_APB1_USBD;
    RCU_APB1RST &= ~RCU_APB1_USBD;
    configured = attached = started = false;
    return true;
}

#define USB_FRAMES_GONE_MS 20U
static uint16_t frame_no;
static uint32_t frame_at;

// A pulled cable or a sleeping host stops the frames without a reset (the suspend interrupt is unused)
bool usb_configured(void) {
    uint16_t fn = U_STAT & 0x7FFU;
    uint32_t now = board_millis();
    if (fn != frame_no) {
        frame_no = fn;
        frame_at = now;
    }
    return configured && now - frame_at < USB_FRAMES_GONE_MS;
}
bool usb_tx_busy(void) { return tx_busy || msc_busy(); }

static void rearm_cb(struct scpi_chan *c) {
    struct hwchan *h = (struct hwchan *)c;
    uint32_t m = irq_lock();
    c->ready = false;
    if (configured && !h->halted_out && !need_flush) arm_chan(h);
    irq_unlock(m);
}

static void flush(void) {
    uint32_t m = irq_lock();
    need_flush = false;
    chan_reset(&vendor.c);
    chan_reset(&cdc.c);
    if (configured && !vendor.halted_out) arm_chan(&vendor);
    if (configured && !cdc.halted_out) arm_chan(&cdc);
    msc_service();
    irq_unlock(m);
}

void usb_poll(void) {
    if (!attached) {
        if (!started || (int32_t)(board_millis() - attach_at) < 0) return;
        gpio_clear(PULLUP_PORT, PULLUP_PIN);
        attached = true;
    }
    if (need_flush) flush();
    uint32_t now = board_millis();
    if (rd.more && !tx_busy) {  // a reset or halt dropped a streamed reply before its end
        reply_rd_drop(&rd);
        need_more = false;
    }
    if (tx_busy && tx_ch == &cdc && now - tx_t > CDC_TX_STUCK_MS) {  // nobody reads the serial port: the reply is dropped
        uint32_t m = irq_lock();
        tx_busy = false;
        need_more = false;
        ep_tx_stat(USBD_EP_CDC, ST_NAK);
        irq_unlock(m);
    }
    if (need_more && rd.more) stream_refill();
    if (!configured) return;
    usbfs_poll(now, msc_last_activity(), msc_busy());
    msc_poll(now, !tx_busy);  // a command block waits while a reply holds the shared buffer
    uint32_t m = irq_lock();
    msc_service();
    chan_idle(&vendor.c, now);  // a block stalled 3 s is dropped; its endpoint stays armed
    chan_idle(&cdc.c, now);
    irq_unlock(m);
    __asm volatile("" ::: "memory");  // the line buffers were filled by the IRQ
    if (tx_busy || msc_busy() || need_flush) return;
    int i = chans_poll(chans, 2, &chan_rr, &out, rearm_cb);
    if (i >= 0) tx_start(i == 0 ? &vendor : &cdc);  // the next line waits until this reply is out
}
