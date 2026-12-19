// BLE Nordic UART Service <-> HDS25S internal UART (8N1 at LINK_BAUD, link_baud.h), light-sleeping between BLE events; a command keeps
// it awake until the reply is quiet, a query until its reply line is in (replywait.h; no UART in light sleep). Scope off (TX low
// for 1 ms) -> deep sleep until TX is high.
// The scope's output goes UART driver ring -> B64 lines decoded (b64rx.h) -> a large FIFO (allocated after BLE starts) ->
// notifications, so a host gets binary replies as USB carries them; the FIFO's level drives XON/XOFF toward the scope (flow.h),
// so a screenshot that the radio carries slower than the line fills is held, not lost.
// Counters in RTC memory (diag.c) are read over BLE with the OTA control command STATS.
// The clock runs on in deep sleep: it carries the scope's date and time while the scope is off (clocksync.h).
#include <string.h>
#include <sys/time.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "b64rx.h"
#include "clockrate.h"
#include "clocksync.h"
#include "diag.h"
#include "fifo.h"
#include "flow.h"
#include "idn.h"
#include "link_baud.h"
#include "ota.h"
#include "replywait.h"
#include "rssitag.h"

#define PIN_TX 3   // C3 TX -> scope RX
#define PIN_RX 4   // C3 RX <- scope TX (idles high while the scope is on)
// GPIO8 (the board's blue LED, lit when low; a strapping pin) is left unconfigured: the C3 sits in a closed case
#define UART_PORT UART_NUM_1
#define NAME "HDS25S"
// Fast for 30 s after boot or a disconnect, then slow: Apple's Accessory Design Guidelines (0.625 ms units).
// Slow stays 152.5 ms: macOS connects took up to 8.8 s at 500 ms
#define ADV_FAST_ITVL 32   // 20 ms
#define ADV_SLOW_ITVL 244  // 152.5 ms
#define ADV_FAST_MS 30000
#define REPLY_TIMEOUT_MS 2000  // stay awake this long for a reply to start (a query: until its reply line, replywait.h)
#define REPLY_QUIET_MS 30      // reply over once the UART is quiet this long after a line end ...
#define REPLY_MIDLINE_MS 250   // ... but a reply cut mid-line (a streamed B64 line) may only be paused
#define NOTIFY_WAIT_US 600000  // a notification waits this long for BLE buffers before its data is dropped
#define UART_RING 8192         // the UART driver's RX ring: 55 ms of a full-rate reply at 1.5 Mbaud, emptied into the FIFO
#define FIFO_TARGET (16 * 1024)  // holds a PNG screenshot or a deep record (<= 10 KB, decoded) without a pause; XON/XOFF covers more
#define FIFO_MIN UART_RING        // never less than the ring this replaces (taken from the heap before BLE starts, kept if no larger block fits)
#define HEAP_RESERVE (48 * 1024)  // free heap left after the FIFO: BLE connections, OTA, the light-sleep CPU retention (1.7 KB)
#define FLOW_CHECK_MS 10          // flow-control check interval while paused or repeating XON
#define OFF_MS 1000            // scope TX low this long = scope off (short: GPIO3 feeds the dead scope till then)
#define CHECK_MS 250
#define SYNC_BOOT_MS 2000        // the scope's start (stage 0, loader, main image) before the first clock sync
#define SYNC_AFTER_MS 2000       // after a BLE host leaves (a time it set reaches us)
#define SYNC_EVERY_MS (10 * 60 * 1000)  // and now and then with none connected (a time set over USB)
#define SYNC_WAIT_MS 1000        // for the scope's reply: three tries, 20 at the start (the scope's boot outlasted 6 s)

static const char *TAG = "bridge";

// 6E400001/2/3-B5A3-F393-E0A9-E50E24DCCA9E, little-endian
#define NUS_UUID(b) BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, b, 0x00, 0x40, 0x6e)
static const ble_uuid128_t NUS_SVC = NUS_UUID(0x01), NUS_RX = NUS_UUID(0x02), NUS_TX = NUS_UUID(0x03);

static uint16_t tx_handle;
static uint16_t conn = BLE_HS_CONN_HANDLE_NONE;
static uint8_t own_addr_type;
static QueueHandle_t uart_queue;
static esp_pm_lock_handle_t awake_lock;
static bool awake_held = false;  // these two under awake_mux
static int64_t awake_until_us;
static portMUX_TYPE awake_mux = portMUX_INITIALIZER_UNLOCKED;
static esp_timer_handle_t awake_timer;
static int64_t conn_start_us;
static int64_t adv_fast_until_us;  // advertise fast until then (boot, disconnect)
static struct fifo fifo;
static struct flow flow;
static portMUX_TYPE flow_mux = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t notify_handle;
static esp_timer_handle_t link_timer;
static int link_stage;
static uint8_t *fifo_floor;  // FIFO_MIN bytes taken before BLE starts, while the heap is whole; freed if a larger block fits

// The clock: its offset east of UTC and the UTC a host set it at (0: no time), kept in deep sleep
static RTC_DATA_ATTR struct {
  int32_t tz_min;
  uint32_t stamp;
} clk;
// The deep-sleep rate (clockrate.h) and the time by our clock when deep sleep began (0: none); the rate also in NVS,
// which outlives a reset or an update, one key per slow clock source
static RTC_DATA_ATTR struct clockrate rate;
static RTC_DATA_ATTR int64_t sleep_at_us;
#define RATE_NS "clock"
#ifdef CONFIG_RTC_CLK_SRC_INT_8MD256
#define RATE_KEY "ppm_8md256"
#else
#define RATE_KEY "ppm_rc"
#endif
static volatile bool sync_capture;  // the scope's next line is the sync's reply: uart_task keeps it from the FIFO
static struct clocksync_rx sync_rx;
static SemaphoreHandle_t sync_done;
static TaskHandle_t clock_handle;

// --- awake lock: held from a command until its reply has gone quiet ---------------------------------------

static struct replywait wait;  // query lines owed a reply, under wait_mux (host task and UART task)
static portMUX_TYPE wait_mux = portMUX_INITIALIZER_UNLOCKED;

static uint32_t uptime_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

// Timer callback: release only once the deadline has passed; a later awake_for() may have moved it.
static void awake_release(void *arg) {
  int64_t left = 0;
  portENTER_CRITICAL(&awake_mux);
  if (awake_held) {
    left = awake_until_us - esp_timer_get_time();
    if (left <= 0) {
      awake_held = false;
      esp_pm_lock_release(awake_lock);
    }
  }
  portEXIT_CRITICAL(&awake_mux);
  if (left > 0) esp_timer_start_once(awake_timer, left);
}

// Stay awake until ms from now, or longer while a query's reply is owed (replacing the deadline: reply data shortens a
// command's 2 s wait to 30 ms).
static void awake_for(uint32_t ms) {
  portENTER_CRITICAL(&wait_mux);
  uint32_t e0 = wait.expired, owed = replywait_left(&wait, uptime_ms());
  DIAG_ADD(wait_expired, wait.expired - e0);
  portEXIT_CRITICAL(&wait_mux);
  if (owed > ms) ms = owed;
  portENTER_CRITICAL(&awake_mux);
  awake_until_us = esp_timer_get_time() + (int64_t)ms * 1000;
  if (!awake_held) {
    awake_held = true;
    esp_pm_lock_acquire(awake_lock);
  }
  portEXIT_CRITICAL(&awake_mux);
  esp_timer_stop(awake_timer);
  esp_timer_start_once(awake_timer, (uint64_t)ms * 1000);
}

// --- BLE ---------------------------------------------------------------------------------------------------

static struct rssitag rssi_tag;  // the host's current line, host task only (reset per connection)
static struct replywait_line host_line;  // the same line, for replywait.h

// Lines from a host that the scope will answer: the bridge stays awake for their replies
static void host_queries(const uint8_t *p, size_t n) {
  unsigned q = replywait_scan(&host_line, p, n);
  if (!q) return;
  portENTER_CRITICAL(&wait_mux);
  uint32_t e0 = wait.expired;
  replywait_sent(&wait, q, uptime_ms());
  DIAG_ADD(wait_expired, wait.expired - e0);
  DIAG_ADD(queries, q);
  portEXIT_CRITICAL(&wait_mux);
}

// A new host, or none: no line half read, no reply owed
static void host_reset(void) {
  rssi_tag = (struct rssitag){0};
  host_line = (struct replywait_line){0};
  portENTER_CRITICAL(&wait_mux);
  wait.pending = 0;
  portEXIT_CRITICAL(&wait_mux);
}

static int nus_access(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt, void *arg) {
  if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
  uint8_t buf[256];
  uint16_t len = 0;
  if (ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof buf, &len)) return BLE_ATT_ERR_INSUFFICIENT_RES;
  host_queries(buf, len);
  awake_for(REPLY_TIMEOUT_MS);  // before sending: the reply can start within milliseconds
  // SYST:WIRE:RSSI? alone on its line goes on with this link's level (rssitag.h); a local HCI read, on the host task
  uint16_t from = 0;
  for (uint16_t i = 0; i < len; i++) {
    if (!rssitag_byte(&rssi_tag, buf[i])) continue;
    char tag[8];
    int8_t dbm = 127;
    int n = ble_gap_conn_rssi(conn_handle, &dbm) == 0 ? rssitag_text(tag, dbm) : 0;
    uart_write_bytes(UART_PORT, buf + from, i - from);
    if (n > 0) uart_write_bytes(UART_PORT, tag, (size_t)n);
    from = i;
  }
  uart_write_bytes(UART_PORT, buf + from, len - from);
  return 0;
}

static const struct ble_gatt_svc_def services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = &NUS_SVC.u,
     .characteristics = (struct ble_gatt_chr_def[]){
         {.uuid = &NUS_RX.u, .access_cb = nus_access, .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP},
         {.uuid = &NUS_TX.u, .access_cb = nus_access, .flags = BLE_GATT_CHR_F_NOTIFY, .val_handle = &tx_handle},
         {0}}},
    {0}};

static int gap_event(struct ble_gap_event *e, void *arg);

static void advertise(void) {
  struct ble_hs_adv_fields f = {0};
  f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
  f.uuids128 = &NUS_SVC;
  f.num_uuids128 = 1;
  f.uuids128_is_complete = 1;
  f.name = (uint8_t *)NAME;
  f.name_len = strlen(NAME);
  f.name_is_complete = 1;
  int rc = ble_gap_adv_set_fields(&f);
  if (rc) ESP_LOGE(TAG, "adv fields: %d", rc);
  struct ble_gap_adv_params p = {.conn_mode = BLE_GAP_CONN_MODE_UND, .disc_mode = BLE_GAP_DISC_MODE_GEN};
  int64_t fast_ms = (adv_fast_until_us - esp_timer_get_time()) / 1000;
  p.itvl_min = p.itvl_max = fast_ms > 0 ? ADV_FAST_ITVL : ADV_SLOW_ITVL;
  // The fast phase ends in an ADV_COMPLETE (timeout), which restarts advertising at the slow interval
  rc = ble_gap_adv_start(own_addr_type, NULL, fast_ms > 0 ? (int32_t)fast_ms : BLE_HS_FOREVER, &p, gap_event, NULL);
  if (rc) ESP_LOGE(TAG, "adv start: %d", rc);
}

// Connection interval, latency and supervision timeout as the central set them (they decide how long a stall may last).
static void note_conn_params(uint16_t handle) {
  struct ble_gap_conn_desc d;
  if (ble_gap_conn_find(handle, &d)) return;
  dg.c.itvl = d.conn_itvl;
  dg.c.latency = d.conn_latency;
  dg.c.timeout = d.supervision_timeout;
}

// What the bridge asks of the central, one request at a time (the link layer runs one procedure at a time): longer data
// packets, the 2M PHY, then a shorter connection interval. The central decides; every answer is kept for STATS 5 and none
// can break the link (a refusal, an error code or no answer at all leaves it as it is).
#define LINK_FIRST_MS 1000  // after the connection has settled (the central's own setup first)
#define LINK_GAP_MS 700
static void link_request(void *arg) {
  uint16_t c = conn;
  if (c == BLE_HS_CONN_HANDLE_NONE) return;
  int rc = 0;
  bool more = true;
  switch (link_stage++) {
    case 0:  // 251 bytes: the longest the link layer allows; 2120 us = (251 + 14) bytes at 1M
      rc = ble_gap_set_data_len(c, 251, 2120);
      dg.c.rc_dle = (uint32_t)rc;
      break;
    case 1:
      rc = ble_gap_set_prefered_le_phy(c, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_2M_MASK, BLE_GAP_LE_PHY_CODED_ANY);
      dg.c.rc_phy = (uint32_t)rc;
      break;
    default: {  // 7.5-15 ms in 1.25 ms units, no latency, 4 s supervision; macOS commonly grants 15 ms
      struct ble_gap_upd_params p = {.itvl_min = 6, .itvl_max = 12, .latency = 0, .supervision_timeout = 400};
      rc = ble_gap_update_params(c, &p);
      dg.c.rc_itvl = (uint32_t)rc;
      more = false;
      break;
    }
  }
  ESP_LOGI(TAG, "link request %d: rc %d", link_stage - 1, rc);
  if (more) esp_timer_start_once(link_timer, (uint64_t)LINK_GAP_MS * 1000);
}

static int gap_event(struct ble_gap_event *e, void *arg) {
  switch (e->type) {
    case BLE_GAP_EVENT_CONNECT:
      if (e->connect.status == 0) {
        conn = e->connect.conn_handle;
        conn_start_us = esp_timer_get_time();
        host_reset();  // a new host's first line
        DIAG_INC(conns);
        dg.c.phy = 0x11;  // every connection starts on 1M, 27-byte data packets
        dg.c.dle_tx = dg.c.dle_rx = 27;
        note_conn_params(conn);
        link_stage = 0;
        esp_timer_stop(link_timer);
        esp_timer_start_once(link_timer, (uint64_t)LINK_FIRST_MS * 1000);
        ESP_LOGI(TAG, "connected");
      } else {
        advertise();
      }
      break;
    case BLE_GAP_EVENT_DISCONNECT:
      conn = BLE_HS_CONN_HANDLE_NONE;
      host_reset();  // nobody waits for a reply now
      esp_timer_stop(link_timer);
      DIAG_INC(disconnects);
      memmove(&dg.c.reasons[1], &dg.c.reasons[0], sizeof dg.c.reasons - sizeof dg.c.reasons[0]);
      dg.c.reasons[0] = (uint32_t)e->disconnect.reason;
      dg.c.last_conn_s = (uint32_t)((esp_timer_get_time() - conn_start_us) / 1000000);
      ESP_LOGI(TAG, "disconnected (%d)", e->disconnect.reason);
      ota_on_disconnect();
      if (clock_handle) xTaskNotifyGive(clock_handle);  // the host may have set the time
      adv_fast_until_us = esp_timer_get_time() + (int64_t)ADV_FAST_MS * 1000;
      advertise();
      break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
      if (e->adv_complete.reason != 0) advertise();  // 0: ended by a connection
      break;
    case BLE_GAP_EVENT_MTU:
      dg.c.mtu = e->mtu.value;
      ESP_LOGI(TAG, "mtu %d", e->mtu.value);
      break;
    case BLE_GAP_EVENT_CONN_UPDATE:
      DIAG_INC(conn_updates);
      note_conn_params(e->conn_update.conn_handle);
      break;
    case BLE_GAP_EVENT_PHY_UPDATE_COMPLETE:
      if (e->phy_updated.status == 0) dg.c.phy = (uint32_t)(e->phy_updated.tx_phy << 4 | e->phy_updated.rx_phy);
      ESP_LOGI(TAG, "phy status %d tx %d rx %d", e->phy_updated.status, e->phy_updated.tx_phy, e->phy_updated.rx_phy);
      break;
    case BLE_GAP_EVENT_DATA_LEN_CHG:
      dg.c.dle_tx = e->data_len_chg.max_tx_octets;
      dg.c.dle_rx = e->data_len_chg.max_rx_octets;
      ESP_LOGI(TAG, "data length tx %d rx %d", e->data_len_chg.max_tx_octets, e->data_len_chg.max_rx_octets);
      break;
  }
  return 0;
}

static bool scope_answered;  // self-test result, set before BLE starts

static void on_sync(void) {
  ble_hs_util_ensure_addr(0);
  ble_hs_id_infer_auto(0, &own_addr_type);
  if (!ota_confirm_if_pending(scope_answered)) {  // BLE is up; a new image also needs the scope to answer
    ESP_LOGE(TAG, "new image failed its self-test: rebooting into the previous one");
    esp_restart();
  }
  adv_fast_until_us = esp_timer_get_time() + (int64_t)ADV_FAST_MS * 1000;
  advertise();
  ESP_LOGI(TAG, "advertising as " NAME);
}

static void host_task(void *arg) {
  nimble_port_run();
  nimble_port_freertos_deinit();
}

static void ble_init(void) {
  ESP_ERROR_CHECK(nimble_port_init());
  ble_hs_cfg.sync_cb = on_sync;
  ble_svc_gap_init();
  ble_svc_gatt_init();
  ESP_ERROR_CHECK(ble_gatts_count_cfg(services));
  ESP_ERROR_CHECK(ble_gatts_add_svcs(services));
  ESP_ERROR_CHECK(ble_gatts_count_cfg(ota_services));
  ESP_ERROR_CHECK(ble_gatts_add_svcs(ota_services));
  ble_svc_gap_device_name_set(NAME);
  nimble_port_freertos_init(host_task);
}

// --- UART: scope replies -> FIFO -> notifications ---------------------------------------------------------

// The FIFO's level against the marks: one XOFF or XON byte to the scope when it is due (flow.h). Called from both tasks,
// after each put and each take, and on a timer while paused (the scope ends a pause nobody repeats).
static void flow_check(void) {
  portENTER_CRITICAL(&flow_mux);
  enum flow_action a = flow_step(&flow, fifo_level(&fifo), (uint32_t)(esp_timer_get_time() / 1000));
  uint32_t pause_ms = flow.last_pause_ms;
  portEXIT_CRITICAL(&flow_mux);
  if (a == FLOW_NONE) return;
  uint8_t b = flow_byte(a);
  awake_for(REPLY_MIDLINE_MS);  // the scope answers with data: no light sleep until it does
  uart_write_bytes(UART_PORT, &b, 1);
  switch (a) {
    case FLOW_SEND_XOFF: DIAG_INC(xoff); break;
    case FLOW_SEND_XON:
      DIAG_INC(xon);
      DIAG_MAX(pause_ms_max, pause_ms);
      break;
    default: DIAG_INC(flow_repeats); break;
  }
}

// One notification of data[0..k). Buffers full (ENOMEM): wait for the radio (1 tick, 1 ms), then drop the chunk and count it;
// any other error drops it too (e.g. the link is gone).
static void notify_chunk(const uint8_t *data, size_t k) {
  uint16_t c = conn;
  if (c == BLE_HS_CONN_HANDLE_NONE) return;
  int64_t give_up = esp_timer_get_time() + NOTIFY_WAIT_US;
  uint32_t tries = 0;
  int rc;
  for (;;) {
    struct os_mbuf *om = ble_hs_mbuf_from_flat(data, k);  // NimBLE frees om even when notify fails
    rc = om ? ble_gatts_notify_custom(c, tx_handle, om) : BLE_HS_ENOMEM;
    if (rc != BLE_HS_ENOMEM || esp_timer_get_time() > give_up) break;
    if (!(tries++ & 31)) awake_for(REPLY_MIDLINE_MS);  // no light sleep while the reply waits on the radio
    vTaskDelay(1);
  }
  if (tries) {
    DIAG_ADD(nomem_retries, tries);
    DIAG_MAX(retry_max, tries);
  }
  if (rc == 0) {
    DIAG_INC(notif);
    DIAG_ADD(notif_bytes, k);
    return;
  }
  dg.c.last_notify_rc = (uint32_t)rc;
  if (rc == BLE_HS_ENOMEM) {
    DIAG_INC(dropped_chunks);
  } else {
    DIAG_INC(notify_err);
  }
  DIAG_ADD(dropped_bytes, k);
}

// Takes the FIFO out for the radio, one MTU at a time, for as long as there is something in it
static void notify_task(void *arg) {
  unsigned sent = 0;
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    const uint8_t *p;
    uint32_t k;
    while ((k = fifo_peek(&fifo, &p)) != 0) {
      uint16_t c = conn;
      size_t mtu = c == BLE_HS_CONN_HANDLE_NONE ? 23 : ble_att_mtu(c);
      size_t chunk = mtu > 23 ? mtu - 3 : 20;
      if (k > chunk) k = (uint32_t)chunk;
      notify_chunk(p, k);
      fifo_take(&fifo, k);
      flow_check();
      if (!(++sent & 7U)) awake_for(REPLY_MIDLINE_MS);  // a backlog drains for seconds: keep the lock until it is out
    }
  }
}

// The scope's reply lines (each '\n' bound for the host) pay off what replywait.h counted
static void reply_lines(const uint8_t *p, size_t n) {
  unsigned lines = 0;
  for (size_t i = 0; i < n; i++) lines += p[i] == '\n';
  if (!lines) return;
  portENTER_CRITICAL(&wait_mux);
  uint32_t e0 = wait.expired;
  replywait_replied(&wait, lines, uptime_ms());
  DIAG_ADD(wait_expired, wait.expired - e0);
  portEXIT_CRITICAL(&wait_mux);
}

static struct b64rx b64;  // uart_task only

// The decoder's counters into STATS 8 (diag.c)
static void b64_counters(uint32_t lines0, uint32_t bad0) {
  DIAG_ADD(b64_lines, b64.lines - lines0);
  DIAG_ADD(b64_bad, b64.bad - bad0);
}

static void uart_task(void *arg) {
  static uint8_t buf[1024];
  static uint8_t host[sizeof buf + B64RX_SLACK];  // buf with its B64 lines decoded: what the host gets
  uart_event_t ev;
  for (;;) {
    bool timed = flow_busy(&flow);
    if (!xQueueReceive(uart_queue, &ev, timed ? pdMS_TO_TICKS(FLOW_CHECK_MS) : portMAX_DELAY)) {
      flow_check();
      continue;
    }
    switch (ev.type) {
      case UART_DATA:
        for (int round = 0; round < 16; round++) {  // everything the driver holds, up to 16 KB, before waiting for the next event
          size_t avail = 0;
          uart_get_buffered_data_len(UART_PORT, &avail);
          DIAG_MAX(ring_peak, avail);
          int n = uart_read_bytes(UART_PORT, buf, avail < sizeof buf ? avail : sizeof buf, 0);
          if (n <= 0) break;
          if (sync_capture) {  // the clock sync's reply: never forwarded
            size_t used;
            if (clocksync_rx(&sync_rx, buf, (size_t)n, &used)) {
              sync_capture = false;
              xSemaphoreGive(sync_done);
            }
            memmove(buf, buf + used, (size_t)n - used);
            n -= (int)used;
            if (n == 0) continue;
          }
          DIAG_INC(rx_events);
          DIAG_ADD(rx_bytes, n);
          reply_lines(buf, (size_t)n);
          awake_for(buf[n - 1] == '\n' ? REPLY_QUIET_MS : REPLY_MIDLINE_MS);  // more of the reply may follow
          uint32_t lines0 = b64.lines, bad0 = b64.bad;
          uint32_t m = (uint32_t)b64rx_feed(&b64, buf, (size_t)n, host);
          b64_counters(lines0, bad0);
          if (m) {  // nothing when the bytes were only a B64 line's end or a quad's start
            uint32_t put = fifo_put(&fifo, host, m);
            if (put < m) DIAG_ADD(fifo_drop, m - put);
            DIAG_MAX(fifo_peak, fifo.peak);
            xTaskNotifyGive(notify_handle);
          }
          flow_check();
        }
        break;
      case UART_FIFO_OVF:
      case UART_BUFFER_FULL:
        if (ev.type == UART_FIFO_OVF) DIAG_INC(fifo_ovf);
        else DIAG_INC(buf_full);
        uart_flush_input(UART_PORT);
        xQueueReset(uart_queue);
        {
          uint32_t bad0 = b64.bad;
          b64rx_lost(&b64);  // a B64 line under way is out of step: the rest of it is dropped
          b64_counters(b64.lines, bad0);
        }
        break;
      case UART_FRAME_ERR: DIAG_INC(frame_err); break;
      case UART_PARITY_ERR: DIAG_INC(parity_err); break;
      case UART_BREAK: DIAG_INC(rx_break); break;
      default: break;
    }
  }
}

// After BLE is up: the FIFO as large as the heap allows, up to 128 KB, in 4 KB steps, always leaving the reserve (BLE
// connections, OTA and light sleep's CPU retention allocate later). The floor is the 8 KB block fifo_reserve() took before BLE
// started, so it needs no static copy; it is given back once a larger block is in.
static void fifo_reserve(void) {
  fifo_floor = heap_caps_malloc(FIFO_MIN, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!fifo_floor) {  // 8 KB of a heap nothing else has used yet: the system is not in a state to run
    ESP_LOGE(TAG, "no %u bytes for the UART FIFO before BLE starts", (unsigned)FIFO_MIN);
    abort();
  }
}

static void fifo_setup(void) {
  const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  uint8_t *p = NULL;
  uint32_t size = FIFO_MIN;
  uint32_t room = esp_get_free_heap_size();
  room = room > HEAP_RESERVE ? room - HEAP_RESERVE : 0;
  uint32_t largest = (uint32_t)heap_caps_get_largest_free_block(caps);
  uint32_t want = (room < largest ? room : largest) / 4096U * 4096U;
  if (want > FIFO_TARGET) want = FIFO_TARGET;
  for (; want > FIFO_MIN && !p; want -= 4096U) {  // normally the first try: a failure steps down
    p = heap_caps_malloc(want, caps);
    if (p) size = want;
  }
  if (p) {
    heap_caps_free(fifo_floor);
  } else {
    p = fifo_floor;
  }
  fifo_floor = NULL;
  fifo_init(&fifo, p, size);
  flow_init(&flow, size);
  dg.fifo_size = size;
  dg.fifo_high = flow.high;
  dg.fifo_low = flow.low;
  dg.heap_at_fifo = esp_get_free_heap_size();
  ESP_LOGI(TAG, "UART FIFO %lu bytes (XOFF at %lu, XON at %lu); free heap %lu before, %lu after, minimum %lu, largest block %lu",
           (unsigned long)size, (unsigned long)flow.high, (unsigned long)flow.low, (unsigned long)(room + HEAP_RESERVE),
           (unsigned long)dg.heap_at_fifo, (unsigned long)esp_get_minimum_free_heap_size(), (unsigned long)largest);
}

static void uart_init(void) {
  uart_config_t c = {.baud_rate = LINK_BAUD,
                     .data_bits = UART_DATA_8_BITS,
                     .parity = UART_PARITY_DISABLE,
                     .stop_bits = UART_STOP_BITS_1,
                     .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
                     .source_clk = UART_SCLK_XTAL};  // XTAL: baud stays right while the CPU clock scales
  ESP_ERROR_CHECK(uart_driver_install(UART_PORT, UART_RING, 0, 32, &uart_queue, 0));
  ESP_ERROR_CHECK(uart_param_config(UART_PORT, &c));
  // The 128-byte hardware FIFO interrupts at 32, not ESP-IDF's 120: at 1.5 Mbaud 120 left 53 us before an overrun, 32 leaves 640
  ESP_ERROR_CHECK(uart_set_rx_full_threshold(UART_PORT, 32));
  ESP_ERROR_CHECK(uart_set_pin(UART_PORT, PIN_TX, PIN_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
  // Weakest drive (~5 mA): limits what TX pushes into the scope's RX clamp diode in the 1 s after it powers off
  ESP_ERROR_CHECK(gpio_set_drive_capability(PIN_TX, GPIO_DRIVE_CAP_0));
  // Pull RX down, not up, so a powered-off scope reads low.
  gpio_set_pull_mode(PIN_RX, GPIO_PULLDOWN_ONLY);
}


// After a BLE update: does the scope answer *IDN? through this image's UART? Run before uart_task starts.
static bool scope_self_test(void) {
  uint8_t buf[64];
  size_t got = 0;
  bool ok = false;
  buf[0] = 0;
  for (int attempt = 0; attempt < 2 && !ok; attempt++) {  // a line the scope missed (it may be busy) is asked again
    uart_write_bytes(UART_PORT, "*IDN?\n", 6);
    for (int64_t end = esp_timer_get_time() + 1250000; esp_timer_get_time() < end && got < sizeof buf - 1 && !ok;) {
      int n = uart_read_bytes(UART_PORT, buf + got, sizeof buf - 1 - got, pdMS_TO_TICKS(50));
      if (n > 0) got += n;
      buf[got] = 0;
      ok = idn_ok((char *)buf);
    }
  }
  uart_flush_input(UART_PORT);
  xQueueReset(uart_queue);
  ESP_LOGI(TAG, "self-test: scope %s", ok ? "answered" : "silent");
#ifdef SELFTEST_FAIL
  return false;  // rollback test image
#endif
  return ok;
}

// --- clock -------------------------------------------------------------------------------------------------

static int64_t now_us(void) {
  struct timeval tv;
  gettimeofday(&tv, NULL);
  return (int64_t)tv.tv_sec * 1000000 + tv.tv_usec;
}

static void rate_load(void) {
  nvs_handle_t h;
  int32_t ppm;
  if (nvs_open(RATE_NS, NVS_READONLY, &h) != ESP_OK) return;
  if (nvs_get_i32(h, RATE_KEY, &ppm) == ESP_OK && ppm <= CLOCKRATE_MAX_PPM && ppm >= -CLOCKRATE_MAX_PPM) rate.ppm = ppm;
  nvs_close(h);
}

// A host set the time to UTC (0: we had none to compare): learn the rate from our error, keep it in NVS
static void rate_learn(uint32_t utc) {
  int64_t error_s = now_us() / 1000000 - (int64_t)utc;
  uint32_t slept = rate.slept_s;
  if (!utc) {
    rate.slept_s = 0;
    return;
  }
  if (!clockrate_learn(&rate, error_s)) return;
  ESP_LOGI(TAG, "clock: %lld s off after %lu s of deep sleep: rate now %ld ppm", (long long)error_s, (unsigned long)slept,
           (long)rate.ppm);
  nvs_handle_t h;
  if (nvs_open(RATE_NS, NVS_READWRITE, &h) != ESP_OK) return;
  if (nvs_set_i32(h, RATE_KEY, rate.ppm) == ESP_OK) nvs_commit(h);
  nvs_close(h);
}

// Back from deep sleep: the learned rate taken off the time slept (clockrate.h), before the scope asks for the time
static void clock_wake(void) {
  int64_t at = sleep_at_us;
  sleep_at_us = 0;
  if (!at || !clk.stamp) return;
  int64_t now = now_us(), raw = now - at;
  if (raw <= 0) return;
  rate.slept_s += (uint32_t)(raw / 1000000);
  now -= clockrate_fix_us(&rate, raw);
  struct timeval set = {.tv_sec = (time_t)(now / 1000000), .tv_usec = (suseconds_t)(now % 1000000)};
  settimeofday(&set, NULL);
  ESP_LOGI(TAG, "clock: %lld s of deep sleep, %lld ms taken off (%ld ppm)", (long long)(raw / 1000000),
           (long long)(clockrate_fix_us(&rate, raw) / 1000), (long)rate.ppm);
}

// One sync with the scope while no host is connected: our time out, the newer of the two back (clocksync.h)
static void clock_sync(int tries) {
  char cmd[64];
  struct timeval tv;
  gettimeofday(&tv, NULL);
  int len = clocksync_cmd(cmd, sizeof cmd, (uint32_t)tv.tv_sec, (int)clk.tz_min, clk.stamp);
  for (int attempt = 0; attempt < tries; attempt++) {
    if (conn != BLE_HS_CONN_HANDLE_NONE || !gpio_get_level(PIN_RX)) return;  // a host's turn, or the scope is off
    xSemaphoreTake(sync_done, 0);
    sync_rx.len = 0;
    sync_capture = true;
    awake_for(SYNC_WAIT_MS + 100);  // no UART in light sleep
    uart_write_bytes(UART_PORT, cmd, (size_t)len);
    bool got = xSemaphoreTake(sync_done, pdMS_TO_TICKS(SYNC_WAIT_MS)) == pdTRUE;
    sync_capture = false;
    uint32_t utc, stamp;
    int tz;
    if (got && clocksync_take(sync_rx.line, clk.stamp, &utc, &tz, &stamp)) {
      if (stamp > clk.stamp) rate_learn(clk.stamp ? utc : 0);  // a host's new time: our error over the last sleeps
      struct timeval set = {.tv_sec = (time_t)utc, .tv_usec = 0};
      settimeofday(&set, NULL);
      clk.tz_min = tz;
      clk.stamp = stamp;
      ESP_LOGI(TAG, "clock from the scope: %lu, offset %d min, set at %lu", (unsigned long)utc, tz, (unsigned long)stamp);
      return;
    }
    if (got && sync_rx.line[0] >= '0' && sync_rx.line[0] <= '9') return;  // no time on either side
    // else no reply, or another (the loader's "error"): again
    vTaskDelay(pdMS_TO_TICKS(500));
  }
}

static void clock_task(void *arg) {
  vTaskDelay(pdMS_TO_TICKS(SYNC_BOOT_MS));
  clock_sync(20);  // until the scope's main image answers (about 30 s at most)
  for (;;) {
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(SYNC_EVERY_MS))) vTaskDelay(pdMS_TO_TICKS(SYNC_AFTER_MS));
    clock_sync(3);
  }
}

// --- power ------------------------------------------------------------------------------------------------

static int rx_with_pull(gpio_pull_mode_t pull) {
  gpio_set_pull_mode(PIN_RX, pull);
  esp_rom_delay_us(2000);  // let the internal pull (~45 kΩ) charge the line
  return gpio_get_level(PIN_RX);
}

// Scope off = the line low for 1 ms straight. A single low sample says nothing: a reply streaming at full rate
// (the screenshot) is low about half the time, and four samples in a row (OFF_MS) put the bridge to sleep and
// dropped the BLE link after a few seconds. No character is low for 1 ms: its stop bit is high within 90 us.
static bool rx_stuck_low(void) {
  for (int i = 0; i < 20; i++) {
    if (gpio_get_level(PIN_RX)) return false;
    esp_rom_delay_us(50);
  }
  return true;
}

static void sleep_until_scope_on(void) {
  ESP_LOGI(TAG, "scope off: deep sleep");
  DIAG_INC(off_sleeps);
  if (conn != BLE_HS_CONN_HANDLE_NONE) DIAG_INC(off_with_conn);
  dg.c.off_up_s = (uint32_t)(esp_timer_get_time() / 1000000);
  uart_driver_delete(UART_PORT);
  gpio_reset_pin(PIN_TX);  // reset enables a pull-up: disconnect fully so nothing feeds the dead scope's RX
  gpio_set_direction(PIN_TX, GPIO_MODE_DISABLE);
  gpio_set_pull_mode(PIN_TX, GPIO_FLOATING);
  gpio_set_direction(PIN_RX, GPIO_MODE_INPUT);
  dg.off_probe = rx_with_pull(GPIO_PULLUP_ONLY) | 2;  // reported at the next boot: the USB port is gone in sleep
  gpio_set_pull_mode(PIN_RX, GPIO_PULLDOWN_ONLY);
  esp_rom_delay_us(2000);
  // Auto light sleep leaves a timer wake armed: deep sleep ended at once, in a loop (2026-11-23). Clear first.
  esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
  esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown(1ULL << PIN_RX, ESP_GPIO_WAKEUP_GPIO_HIGH);
  sleep_at_us = clk.stamp ? now_us() : 0;  // clock_wake() corrects this sleep
  esp_deep_sleep_start();
}

// Last boots' reset reason and wake causes (GPIO wake 0x80, timer 0x10) are in dg (RTC memory): they survive resets,
// so a log reader that resets the chip on open (reason 11, USB) no longer hides the boot before it.
// Pull-up reads 1 with the scope off: its TX floats and only our pull-down holds it. 0: the scope holds it low.
static void log_boots(void) {
  diag_init();
  DIAG_INC(boots);
  memmove(dg.boot_hist[1], dg.boot_hist[0], sizeof dg.boot_hist - sizeof dg.boot_hist[0]);
  dg.boot_hist[0][0] = esp_reset_reason();
  dg.boot_hist[0][1] = esp_sleep_get_wakeup_causes();
  gpio_set_direction(PIN_RX, GPIO_MODE_INPUT);
  int level = rx_with_pull(GPIO_FLOATING), up = rx_with_pull(GPIO_PULLUP_ONLY), down = rx_with_pull(GPIO_PULLDOWN_ONLY);
  if (dg.boot_hist[0][1] & (1UL << ESP_SLEEP_WAKEUP_GPIO)) {
    DIAG_INC(gpio_wakes);
    if (!level) DIAG_INC(false_wakes);
  }
  ESP_LOGI(TAG, "boots (reset, wake causes), newest first: (%lu,0x%lx) (%lu,0x%lx) (%lu,0x%lx) (%lu,0x%lx)",
           dg.boot_hist[0][0], dg.boot_hist[0][1], dg.boot_hist[1][0], dg.boot_hist[1][1], dg.boot_hist[2][0],
           dg.boot_hist[2][1], dg.boot_hist[3][0], dg.boot_hist[3][1]);
  ESP_LOGI(TAG, "scope TX %d; with pull-up %d, pull-down %d; GPIO wakes %lu, false %lu; before last sleep, "
           "with pull-up %s", level, up, down, (unsigned long)dg.c.gpio_wakes, (unsigned long)dg.c.false_wakes,
           dg.off_probe & 2 ? (dg.off_probe & 1 ? "1 (floats)" : "0 (held low)") : "-");
}

void app_main(void) {
  log_boots();
  esp_err_t err = nvs_flash_init();  // NimBLE keeps its bonding store in NVS
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    nvs_flash_init();
  }
  rate_load();
  clock_wake();

  uart_init();
  if (!ota_confirm_if_pending(false)) scope_answered = scope_self_test();  // only a new, unconfirmed image
  ota_init();

  ESP_ERROR_CHECK(esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "reply", &awake_lock));
  esp_timer_create_args_t a = {.callback = awake_release, .name = "awake"};
  ESP_ERROR_CHECK(esp_timer_create(&a, &awake_timer));
  esp_timer_create_args_t lt = {.callback = link_request, .name = "link"};  // before BLE starts: a connection may come at once
  ESP_ERROR_CHECK(esp_timer_create(&lt, &link_timer));
  esp_pm_config_t pm = {.max_freq_mhz = 160, .min_freq_mhz = 40, .light_sleep_enable = true};
  ESP_ERROR_CHECK(esp_pm_configure(&pm));

  fifo_reserve();  // the floor, before BLE takes its memory
  ble_init();
  fifo_setup();  // after BLE took its memory
  xTaskCreate(notify_task, "notify", 4096, NULL, 11, &notify_handle);
  xTaskCreate(uart_task, "uart", 4096, NULL, 12, NULL);
  sync_done = xSemaphoreCreateBinary();
  xTaskCreate(clock_task, "clock", 3072, NULL, 5, &clock_handle);

  uint32_t low_ms = 0, seen_rx = 0;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(CHECK_MS));
    bool active = dg.c.rx_bytes != seen_rx;  // the scope sent something: it is on
    seen_rx = dg.c.rx_bytes;
    low_ms = !active && rx_stuck_low() ? low_ms + CHECK_MS : 0;
    if (low_ms >= OFF_MS) sleep_until_scope_on();
  }
}
