#include "diag.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "link_baud.h"

#define MAGIC 0x4844533A  // changes with the layout above, so an old image's block is dropped

RTC_NOINIT_ATTR struct diag dg;

void diag_init(void) {
  if (dg.magic != MAGIC) {
    memset(&dg, 0, sizeof dg);
    dg.magic = MAGIC;
  }
}

void diag_clear(void) { memset(&dg.c, 0, sizeof dg.c); }

#define U(x) ((unsigned long)(x))

size_t diag_format(int n, char *buf, size_t cap) {
  const struct diag_counters *c = &dg.c;
  int r;
  switch (n) {
    case 0:
      r = snprintf(buf, cap,
                   "STATS 1 power up=%lus boots=%lu off_sleeps=%lu off_with_conn=%lu off_up_s=%lu gpio_wakes=%lu "
                   "false_wakes=%lu boots(rst,wake)=(%lu,0x%lx)(%lu,0x%lx)(%lu,0x%lx)",
                   U(esp_timer_get_time() / 1000000), U(c->boots), U(c->off_sleeps), U(c->off_with_conn),
                   U(c->off_up_s), U(c->gpio_wakes), U(c->false_wakes), U(dg.boot_hist[0][0]), U(dg.boot_hist[0][1]),
                   U(dg.boot_hist[1][0]), U(dg.boot_hist[1][1]), U(dg.boot_hist[2][0]), U(dg.boot_hist[2][1]));
      break;
    case 1:
      r = snprintf(buf, cap,
                   "STATS 2 uart baud=%lu rx=%lu events=%lu fifo_ovf=%lu buf_full=%lu frame_err=%lu parity_err=%lu break=%lu "
                   "ring_peak=%lu",
                   (unsigned long)LINK_BAUD, U(c->rx_bytes), U(c->rx_events), U(c->fifo_ovf), U(c->buf_full), U(c->frame_err), U(c->parity_err),
                   U(c->rx_break), U(c->ring_peak));
      break;
    case 2:
      r = snprintf(buf, cap,
                   "STATS 3 notify ok=%lu bytes=%lu enomem_retries=%lu retry_max=%lu dropped_chunks=%lu "
                   "dropped_bytes=%lu errors=%lu last_rc=%ld",
                   U(c->notif), U(c->notif_bytes), U(c->nomem_retries), U(c->retry_max), U(c->dropped_chunks),
                   U(c->dropped_bytes), U(c->notify_err), (long)c->last_notify_rc);
      break;
    case 3:
      r = snprintf(buf, cap,
                   "STATS 4 ble conns=%lu disconnects=%lu conn_updates=%lu last_conn_s=%lu itvl=%lu lat=%lu "
                   "timeout=%lu mtu=%lu reasons=0x%lx,0x%lx,0x%lx,0x%lx",
                   U(c->conns), U(c->disconnects), U(c->conn_updates), U(c->last_conn_s), U(c->itvl), U(c->latency),
                   U(c->timeout), U(c->mtu), U(c->reasons[0]), U(c->reasons[1]), U(c->reasons[2]), U(c->reasons[3]));
      break;
    case 4:
      r = snprintf(buf, cap,
                   "STATS 5 link phy=%lu dle_tx=%lu dle_rx=%lu rc_dle=%ld rc_phy=%ld rc_itvl=%ld itvl=%lu",
                   U(c->phy), U(c->dle_tx), U(c->dle_rx), (long)c->rc_dle, (long)c->rc_phy, (long)c->rc_itvl, U(c->itvl));
      break;
    case 5:
      r = snprintf(buf, cap,
                   "STATS 6 flow xoff=%lu xon=%lu repeats=%lu pause_ms_max=%lu fifo_peak=%lu fifo_drop=%lu high=%lu low=%lu",
                   U(c->xoff), U(c->xon), U(c->flow_repeats), U(c->pause_ms_max), U(c->fifo_peak), U(c->fifo_drop),
                   U(dg.fifo_high), U(dg.fifo_low));
      break;
    case 6:
      r = snprintf(buf, cap, "STATS 7 mem fifo=%lu heap_at_fifo=%lu heap_free=%lu heap_min=%lu largest_block=%lu",
                   U(dg.fifo_size), U(dg.heap_at_fifo), U(esp_get_free_heap_size()), U(esp_get_minimum_free_heap_size()),
                   U(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
      break;
    case 7:
      r = snprintf(buf, cap, "STATS 8 reply b64_lines=%lu b64_bad=%lu queries=%lu wait_expired=%lu", U(c->b64_lines),
                   U(c->b64_bad), U(c->queries), U(c->wait_expired));
      break;
    case 8:
      r = snprintf(buf, cap, "STATS END");
      break;
    default:
      return 0;
  }
  return r < 0 ? 0 : (size_t)r < cap ? (size_t)r : cap - 1;
}
