// Minimal USB device stack, written for this firmware (no GD USBD library: its package licence bars
// combining with open-source terms). Enumeration and packets run in IRQ 20; SCPI runs in usb_poll().
#include "usb.h"

#include <stddef.h>
#include <string.h>

#include "board.h"
#include "hw.h"
#include "scpi.h"

// USBD registers (GD32F30x User Manual Rev 3.4, 24.7)
#define UREG(off) (*(volatile uint32_t *)(USBD_BASE + (off)))
#define U_EPCS(n) UREG(4U * (n))
#define U_CTL UREG(0x40U)
#define U_INTF UREG(0x44U)
#define U_DADDR UREG(0x4CU)
#define U_BADDR UREG(0x50U)
#define CTL_STIE (1U << 15)
#define CTL_RSTIE (1U << 10)
#define CTL_CLOSE (1U << 1)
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
enum { ST_DISABLED = 0, ST_STALL = 1, ST_NAK = 2, ST_VALID = 3 };

// Packet memory: 16-bit words on a 32-bit stride. Buffer table at 0, then 64 bytes per buffer.
#define PMA ((volatile uint32_t *)USBD_RAM_BASE)
#define BT(ep, k) PMA[(ep) * 4U + (k)]  // k: 0 tx addr, 1 tx count, 2 rx addr, 3 rx count
#define EP0_RX 0x40U
#define EP0_TX 0x80U
#define EP1_RX 0xC0U
#define EP1_TX 0x100U
#define RXCNT_64 0x8400U  // 32-byte blocks, two of them
#define MPS 64U

#define PULLUP_PORT GPIOB  // PB1: stock drives it high around init and low after (likely low = attached)
#define PULLUP_PIN GPIO_PIN_1
#define ATTACH_DELAY_MS 20U

// --- descriptors -----------------------------------------------------------------------------------------

static const uint8_t dev_desc[18] = {
    18, 1, 0x00, 0x02, 0, 0, 0, MPS, USB_VID & 0xFF, USB_VID >> 8, USB_PID & 0xFF, USB_PID >> 8,
    0x00, 0x01, 1, 2, 3, 1,
};

// One vendor-specific interface; endpoints as stock's SCPI interface (which declared class 5).
static const uint8_t cfg_desc[32] = {
    9, 2, 32, 0, 1, 1, 0, 0x80, 50,           // bus-powered, 100 mA, as stock
    9, 4, 0, 0, 2, 0xFF, 0, 0, 0,             // interface 0, vendor class
    7, 5, 0x81, 2, MPS & 0xFF, MPS >> 8, 0,   // bulk IN 0x81
    7, 5, 0x01, 2, MPS & 0xFF, MPS >> 8, 0,   // bulk OUT 0x01
};

static const char *const strings[] = {"FreeHDS", "FreeHDS HDS25S"};
static char serial[25];

// --- state -----------------------------------------------------------------------------------------------

static uint8_t ctl_buf[2 + 2 * 32];  // replies built on the fly (strings, status)
static const uint8_t *ctl_p;
static size_t ctl_left;
static bool ctl_zlp;
static uint8_t pending_addr;
static uint8_t config;

static volatile bool configured, need_flush, halted_out;
static bool started, attached;
static uint32_t attach_at;

#define RX_SIZE (SCPI_LINE_MAX + MPS)  // a full line plus one packet
static uint8_t rx_buf[RX_SIZE];
static volatile size_t rx_len;
static volatile bool rx_ready;  // set by the IRQ (line or buffer full); RX stays NAK until usb_poll clears it
static bool discarding;         // dropping the rest of an over-long line

static char reply_buf[512];
static scpi_out_t out = {.buf = reply_buf, .cap = sizeof reply_buf};
static const uint8_t newline = '\n';
static const uint8_t *seg_p[3];
static size_t seg_n[3], seg_i, seg_off;
static volatile bool tx_busy;
static bool tx_last_full;
static size_t (*stream)(const uint8_t *rest, size_t rest_n, const uint8_t **next);  // out.more of the reply
static volatile bool need_more;  // the IRQ paused the reply: stream_refill() gets the next piece

// --- helpers ---------------------------------------------------------------------------------------------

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

static void arm_rx1(void) {
    BT(1, 3) = RXCNT_64;
    ep_rx_stat(1, ST_VALID);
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

// --- bulk IN (replies) -----------------------------------------------------------------------------------

static void tx_load(void) {  // IRQ context, or main with interrupts off
    if (stream && seg_i <= 1) {  // a short packet would end the host's read: wait for more data instead
        size_t left = seg_i == 0 ? seg_n[0] - seg_off + seg_n[1] : seg_n[1] - seg_off;
        if (left < MPS) {
            need_more = true;
            return;
        }
    }
    uint8_t pkt[MPS];
    size_t n = 0;
    while (n < MPS && seg_i < 3) {
        size_t avail = seg_n[seg_i] - seg_off;
        if (avail == 0) {
            seg_i++;
            seg_off = 0;
            continue;
        }
        size_t take = avail < MPS - n ? avail : MPS - n;
        memcpy(pkt + n, seg_p[seg_i] + seg_off, take);
        n += take;
        seg_off += take;
    }
    if (n == 0 && !tx_last_full) {  // done; a reply ending on a full packet got its zero-length one
        tx_busy = false;
        return;
    }
    pma_write(EP1_TX, pkt, n);
    BT(1, 1) = n;
    tx_last_full = n == MPS;
    ep_tx_stat(1, ST_VALID);
}

static void tx_start(void) {
    uint32_t m = irq_lock();
    bool dropped = !configured;
    if (configured) {
        seg_p[0] = (const uint8_t *)out.buf;
        seg_n[0] = out.len;
        seg_p[1] = out.ext;
        seg_n[1] = out.ext ? out.ext_len : 0;
        seg_p[2] = &newline;
        seg_n[2] = out.tail_nl ? 1 : 0;
        seg_i = seg_off = 0;
        tx_last_full = false;
        stream = out.more;
        need_more = false;
        tx_busy = true;
        tx_load();
    }
    irq_unlock(m);
    if (dropped && out.more) out.more(NULL, 0, NULL);  // tell a streaming producer it was dropped (review P2)
}

// Main context. stream(rest, rest_n, &next) moves the unsent rest of ext (under one packet) to the start of
// its buffer, appends the next piece and returns the total length; returning rest_n means the reply is done.
static void stream_refill(void) {
    need_more = false;
    size_t off = seg_i == 1 ? seg_off : 0, rest_n = seg_n[1] - off;
    const uint8_t *next = seg_p[1];
    size_t n = stream(rest_n ? seg_p[1] + off : NULL, rest_n, &next);
    uint32_t m = irq_lock();
    if (tx_busy) {  // else a reset dropped the reply meanwhile: usb_poll tells the producer
        if (n == rest_n) {
            stream = NULL;
        } else {
            seg_p[1] = next;
            seg_n[1] = n;
            if (seg_i == 1) seg_off = 0;
        }
        tx_load();
    }
    irq_unlock(m);
}

// --- control endpoint ------------------------------------------------------------------------------------

static void ctl_next(void) {
    size_t n = ctl_left < MPS ? ctl_left : MPS;
    if (n) pma_write(EP0_TX, ctl_p, n);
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

static void ep1_reset_state(bool on) {
    ep_setup(1, EP_BULK, on ? ST_NAK : ST_DISABLED, on ? ST_NAK : ST_DISABLED);
    configured = on;
    halted_out = false;
    tx_busy = false;
    need_more = false;
    need_flush = true;  // usb_poll empties the line buffer and arms OUT
}

static bool get_descriptor(uint16_t wvalue, uint16_t wlength) {
    uint8_t type = (uint8_t)(wvalue >> 8), idx = (uint8_t)wvalue;
    if (type == 1) {
        ctl_send(dev_desc, sizeof dev_desc, wlength);
    } else if (type == 2 && idx == 0) {
        ctl_send(cfg_desc, sizeof cfg_desc, wlength);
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

static bool ep_halt(uint16_t ep, bool halt) {
    if (ep == 0x81) {
        if (halt) {
            ep_tx_stat(1, ST_STALL);
        } else {
            ep_dtg_reset(1, EP_TXDTG);
            ep_tx_stat(1, ST_NAK);
        }
        tx_busy = false;
    } else if (ep == 0x01) {
        halted_out = halt;
        if (halt) {
            ep_rx_stat(1, ST_STALL);
        } else {
            ep_dtg_reset(1, EP_RXDTG);
            if (!rx_ready && !need_flush) {
                arm_rx1();
            } else {
                ep_rx_stat(1, ST_NAK);
            }
        }
    } else {
        return ep == 0x00 || ep == 0x80;
    }
    return true;
}

static void handle_setup(const uint8_t *s) {
    uint8_t rt = s[0], req = s[1];
    uint16_t wvalue = (uint16_t)(s[2] | s[3] << 8), windex = (uint16_t)(s[4] | s[5] << 8);
    uint16_t wlength = (uint16_t)(s[6] | s[7] << 8);
    uint8_t recip = rt & 0x1FU;
    bool ok = true;
    ctl_left = 0;
    ctl_zlp = false;
    if ((rt & 0x60U) != 0) {  // class and vendor requests: none
        ok = false;
    } else if (req == 0) {  // GET_STATUS
        ctl_buf[0] = ctl_buf[1] = 0;
        if (recip == 2) {
            uint32_t v = U_EPCS(windex & 0x0FU);
            if (windex == 0x81) ctl_buf[0] = ((v & EP_TXSTAT) >> 4) == ST_STALL;
            else if (windex == 0x01) ctl_buf[0] = ((v & EP_RXSTAT) >> 12) == ST_STALL;
            else ok = (windex & 0x7FU) == 0;
        }
        if (ok) ctl_send(ctl_buf, 2, wlength);
    } else if ((req == 1 || req == 3) && recip == 2 && wvalue == 0) {  // CLEAR/SET_FEATURE(ENDPOINT_HALT)
        ok = config && ep_halt(windex, req == 3);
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
        ep1_reset_state(config == 1);
        ctl_send(NULL, 0, 0);
    } else if (req == 10 && recip == 1 && config) {  // GET_INTERFACE
        ctl_buf[0] = 0;
        ctl_send(ctl_buf, 1, wlength);
    } else if (req == 11 && recip == 1 && config && wvalue == 0 && windex == 0) {  // SET_INTERFACE
        ctl_send(NULL, 0, 0);
    } else {
        ok = false;
    }
    if (ok) {
        BT(0, 3) = RXCNT_64;
        ep_rx_stat(0, ST_VALID);  // status OUT (or the next SETUP, which is always taken)
    } else {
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
            pma_read(EP0_RX, s, sizeof s);
            ep_clear_rx(0);
            handle_setup(s);
        } else {  // status OUT of an IN transfer
            ep_clear_rx(0);
            BT(0, 3) = RXCNT_64;
            ep_rx_stat(0, ST_VALID);
        }
    }
}

// --- bulk OUT (commands) ---------------------------------------------------------------------------------

static void ep1_event(void) {
    uint32_t v = U_EPCS(1);
    if (v & EP_STRX) {
        ep_clear_rx(1);
        size_t n = BT(1, 3) & 0x3FFU, len = rx_len;
        if (configured && !need_flush && !rx_ready) {
            if (n > RX_SIZE - len) n = RX_SIZE - len;
            pma_read(EP1_RX, rx_buf + len, n);
            rx_len = len + n;
            if (memchr(rx_buf + len, '\n', n) || RX_SIZE - rx_len < MPS) {
                rx_ready = true;  // OUT stays NAK: the host waits until usb_poll has run the line
            } else {
                arm_rx1();
            }
        }
    }
    if (v & EP_STTX) {
        ep_clear_tx(1);
        if (tx_busy) tx_load();
    }
}

static void bus_reset(void) {
    U_BADDR = 0;
    BT(0, 0) = EP0_TX;
    BT(0, 1) = 0;
    BT(0, 2) = EP0_RX;
    BT(0, 3) = RXCNT_64;
    BT(1, 0) = EP1_TX;
    BT(1, 1) = 0;
    BT(1, 2) = EP1_RX;
    BT(1, 3) = RXCNT_64;
    ep_setup(0, EP_CONTROL, ST_NAK, ST_VALID);
    config = 0;
    pending_addr = 0;
    ctl_left = 0;
    ep1_reset_state(false);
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
        } else if (ep == 1) {
            ep1_event();
        } else {
            U_EPCS(ep) = U_EPCS(ep) & EP_KEEP;  // not ours: clear both flags
        }
    }
    U_INTF = 0xFFFFU & ~INTF_OTHERS;  // suspend, wakeup, SOF and errors: unused
}

// --- public ----------------------------------------------------------------------------------------------

bool usb_clock_init(void) {
    if ((RCU_CFG0 & RCU_CFG0_SCSS) != RCU_SCSS_PLL || rcu_ck_sys() != 120000000U) return false;
    RCU_APB1EN &= ~RCU_APB1_USBD;  // the prescaler must not change under a running USBD clock
    RCU_CFG0 = (RCU_CFG0 & ~RCU_CFG0_USBDPSC) | RCU_USBDPSC_DIV2_5;  // 48 MHz from the 120 MHz PLL
    return true;
}

bool usb_init(void) {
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

bool usb_detach(void) {
    if (!started) return false;
    NVIC_DisableIRQ(USBD_LP_CAN0_RX0_IRQn);
    gpio_set(PULLUP_PORT, PULLUP_PIN);
    RCU_APB1RST |= RCU_APB1_USBD;
    RCU_APB1RST &= ~RCU_APB1_USBD;
    configured = attached = started = false;
    return true;
}

bool usb_configured(void) { return configured; }
bool usb_tx_busy(void) { return tx_busy; }

static void flush(void) {
    uint32_t m = irq_lock();
    need_flush = false;
    rx_len = 0;
    rx_ready = false;
    discarding = false;
    if (configured && !halted_out) arm_rx1();
    irq_unlock(m);
}

void usb_poll(void) {
    if (!attached) {
        if (!started || (int32_t)(board_millis() - attach_at) < 0) return;
        gpio_clear(PULLUP_PORT, PULLUP_PIN);
        attached = true;
    }
    if (need_flush) flush();
    if (stream && !tx_busy) {  // a reset or halt dropped a streamed reply before its end
        stream(NULL, 0, NULL);
        stream = NULL;
        need_more = false;
    }
    if (need_more && stream) stream_refill();
    if (!configured || tx_busy || !rx_ready) return;
    __asm volatile("" ::: "memory");  // rx_buf was filled by the IRQ

    size_t start = 0, len = rx_len;
    while (!tx_busy) {
        uint8_t *nl = memchr(rx_buf + start, '\n', len - start);
        if (!nl) break;
        size_t end = (size_t)(nl - rx_buf);
        bool drop = discarding;
        discarding = false;
        bool reply = !drop && scpi_execute((char *)rx_buf + start, end - start, &out);
        start = end + 1;
        if (reply) tx_start();  // the next line waits until this reply is out
    }
    if (need_flush) return;  // a bus reset or new configuration came in meanwhile
    memmove(rx_buf, rx_buf + start, len - start);
    len -= start;
    rx_len = len;
    if (memchr(rx_buf, '\n', len)) return;
    if (len > SCPI_LINE_MAX) {
        scpi_error_push(SCPI_ERR_INPUT_OVERRUN);
        rx_len = 0;
        discarding = true;
    }
    uint32_t m = irq_lock();
    rx_ready = false;
    if (configured && !halted_out && !need_flush) arm_rx1();
    irq_unlock(m);
}
