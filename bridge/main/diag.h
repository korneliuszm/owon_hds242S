// Diagnostics in RTC memory: they survive resets and deep sleep, so they can be read over BLE after a link drop
// (OTA control command STATS, ota.c), when the console is out of reach inside the scope.
#pragma once
#include <stddef.h>
#include <stdint.h>

struct diag_counters {
  uint32_t boots, off_sleeps, off_with_conn, off_up_s, gpio_wakes, false_wakes;  // power: off_up_s = uptime at last sleep
  uint32_t rx_bytes, rx_events, fifo_ovf, buf_full, frame_err, parity_err, rx_break, ring_peak;  // scope UART in
  uint32_t notif, notif_bytes, nomem_retries, retry_max, dropped_chunks, dropped_bytes, notify_err, last_notify_rc;
  uint32_t conns, disconnects, conn_updates, last_conn_s, itvl, latency, timeout, mtu;  // BLE (itvl 1.25 ms, timeout 10 ms)
  uint32_t reasons[4];  // last disconnect reasons, newest first (NimBLE codes: 0x200 + HCI reason)
  uint32_t phy, dle_tx, dle_rx;  // what the central granted: PHY as tx<<4|rx (1 = 1M, 2 = 2M), data packet octets each way
  uint32_t rc_dle, rc_phy, rc_itvl;  // what the bridge's three link requests returned (0 = accepted by the stack; main.c link_request)
  uint32_t xoff, xon, flow_repeats, pause_ms_max, fifo_peak, fifo_drop;  // flow control toward the scope, the UART FIFO (flow.h, fifo.h)
  uint32_t b64_lines, b64_bad;  // the scope's B64 lines decoded for the host, and those found damaged (b64rx.h)
  uint32_t queries, wait_expired;  // host lines owed a reply, and waits for one that ran out (replywait.h)
};

struct diag {
  uint32_t magic;
  uint32_t boot_hist[4][2];  // reset reason, wake causes of the last boots, newest first
  uint32_t off_probe;        // bit 1 set: valid; bit 0: GPIO4 with pull-up just before deep sleep
  uint32_t fifo_size, fifo_high, fifo_low, heap_at_fifo;  // set at start-up by fifo_setup (not cleared by STATS CLEAR)
  struct diag_counters c;
};

extern struct diag dg;

#define DIAG_INC(f) ((void)__atomic_fetch_add(&dg.c.f, 1U, __ATOMIC_RELAXED))
#define DIAG_ADD(f, n) ((void)__atomic_fetch_add(&dg.c.f, (uint32_t)(n), __ATOMIC_RELAXED))
#define DIAG_MAX(f, v) do { uint32_t v_ = (v); if (v_ > dg.c.f) dg.c.f = v_; } while (0)

void diag_init(void);   // first thing at boot: clears everything unless RTC memory holds a valid block
void diag_clear(void);  // zero the counters (keeps the boot history)
// Part 0, 1, ... of the report as one line each (fits one notification); 0 when there is no part n.
size_t diag_format(int n, char *buf, size_t cap);
