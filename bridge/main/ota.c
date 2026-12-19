// BLE update service; protocol in docs/bridge-ota.md. Flash work runs in ota_task, so a long erase never blocks
// the BLE host task.
#include "ota.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_pm.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "psa/crypto.h"

#include "diag.h"

#define CHUNK_MAX 512   // > any data write (MTU 247 - 3 - 4)
#define QUEUE_DEPTH 24  // ~5.6 kB of 240-byte writes: above the host's 4 kB in-flight window
#define ACK_EVERY 2048  // half the host window, so it never stalls waiting

static const char *TAG = "ota";

// a7f2c4e0-5b1d-4c8e-9f3a-2d6b8e1c0001/2/3 (service, control, data), little-endian
#define OTA_UUID(b) BLE_UUID128_INIT(b, 0x00, 0x1c, 0x8e, 0x6b, 0x2d, 0x3a, 0x9f, 0x8e, 0x4c, 0x1d, 0x5b, 0xe0, 0xc4, 0xf2, 0xa7)
static const ble_uuid128_t OTA_SVC = OTA_UUID(0x01), OTA_CTRL = OTA_UUID(0x02), OTA_DATA = OTA_UUID(0x03);

typedef enum { M_DATA, M_BEGIN, M_END, M_ABORT, M_VERSION, M_STATS } kind_t;
typedef struct {
  kind_t kind;
  uint16_t conn;
  uint32_t off;
  uint16_t len;
  uint8_t data[CHUNK_MAX];
} msg_t;

static QueueHandle_t queue;
static uint16_t ctrl_handle;
static esp_pm_lock_handle_t lock;

// State below is touched only by ota_task.
static bool active = false;
static esp_ota_handle_t handle;
static const esp_partition_t *target;
static uint32_t size, received, last_ack;
static uint8_t want_sha[32];
static psa_hash_operation_t sha = PSA_HASH_OPERATION_INIT;

static void reply(uint16_t conn, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void reply(uint16_t conn, const char *fmt, ...) {
  char buf[240];  // one notification at MTU 247
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  if (n < 0) return;
  ESP_LOGI(TAG, "%s", buf);
  struct os_mbuf *om = ble_hs_mbuf_from_flat(buf, n < (int)sizeof buf ? n : sizeof buf - 1);
  if (om) ble_gatts_notify_custom(conn, ctrl_handle, om);
}

static void stop(void) {
  if (!active) return;
  esp_ota_abort(handle);
  psa_hash_abort(&sha);
  esp_pm_lock_release(lock);
  active = false;
}

static int hexbytes(const char *s, uint8_t *out, size_t n) {
  for (size_t i = 0; i < n; i++) {
    unsigned v;
    if (sscanf(s + 2 * i, "%2x", &v) != 1) return -1;
    out[i] = v;
  }
  return 0;
}

static void begin(const msg_t *m) {
  stop();
  char hex[65] = {0};
  unsigned long sz = 0;
  if (sscanf((const char *)m->data, "BEGIN %lu %64s", &sz, hex) != 2 || strlen(hex) != 64 ||
      hexbytes(hex, want_sha, 32)) {
    reply(m->conn, "ERR usage: BEGIN <size> <sha256 hex>");
    return;
  }
  target = esp_ota_get_next_update_partition(NULL);
  if (!target || sz == 0 || sz > target->size) {
    reply(m->conn, "ERR size %lu doesn't fit (slot %lu)", sz, target ? (unsigned long)target->size : 0UL);
    return;
  }
  esp_pm_lock_acquire(lock);  // no light sleep: data keeps arriving
  // Erase sector by sector as data arrives: one up-front erase took seconds and dropped the BLE link (2026-11-23)
  esp_err_t err = esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &handle);
  if (err != ESP_OK) {
    esp_pm_lock_release(lock);
    reply(m->conn, "ERR begin %s", esp_err_to_name(err));
    return;
  }
  sha = (psa_hash_operation_t)PSA_HASH_OPERATION_INIT;
  psa_hash_setup(&sha, PSA_ALG_SHA_256);
  active = true;
  size = sz;
  received = last_ack = 0;
  reply(m->conn, "READY %d", CHUNK_MAX);
}

static void data(const msg_t *m) {
  if (!active) return;
  if (m->off != received) {  // resent or lost data: tell the host where we are, once per position
    if (last_ack != received) {
      last_ack = received;
      reply(m->conn, "ACK %lu", (unsigned long)received);
    }
    return;
  }
  if (received + m->len > size) {
    stop();
    reply(m->conn, "ERR data past the announced size");
    return;
  }
  esp_err_t err = esp_ota_write(handle, m->data, m->len);
  if (err != ESP_OK) {
    stop();
    reply(m->conn, "ERR write %s", esp_err_to_name(err));
    return;
  }
  psa_hash_update(&sha, m->data, m->len);
  received += m->len;
  if (received - last_ack >= ACK_EVERY || received == size) {
    last_ack = received;
    reply(m->conn, "ACK %lu", (unsigned long)received);
  }
}

static void end(const msg_t *m) {
  if (!active) {
    reply(m->conn, "ERR no update in progress");
    return;
  }
  uint8_t got[32];
  size_t n = 0;
  if (received != size) {
    stop();
    reply(m->conn, "ERR got %lu of %lu bytes", (unsigned long)received, (unsigned long)size);
    return;
  }
  psa_status_t ps = psa_hash_finish(&sha, got, sizeof got, &n);
  if (ps != PSA_SUCCESS || memcmp(got, want_sha, 32) != 0) {
    stop();
    reply(m->conn, "ERR sha256 mismatch");
    return;
  }
  esp_err_t err = esp_ota_end(handle);  // also verifies the image's own checksum and hash
  active = false;
  if (err == ESP_OK) err = esp_ota_set_boot_partition(target);
  esp_pm_lock_release(lock);
  if (err != ESP_OK) {
    reply(m->conn, "ERR end %s", esp_err_to_name(err));
    return;
  }
  reply(m->conn, "OK rebooting into %s", target->label);
  vTaskDelay(pdMS_TO_TICKS(500));  // let the notification go out
  esp_restart();
}

static void version(const msg_t *m) {
  const esp_partition_t *run = esp_ota_get_running_partition();
  esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
  esp_ota_get_state_partition(run, &st);
  reply(m->conn, "VERSION %s %s %s", esp_app_get_description()->version, run->label,
        st == ESP_OTA_IMG_PENDING_VERIFY ? "pending" : "confirmed");
}

// The bridge's own diagnostics (diag.c), answered here and never forwarded to the scope; "STATS CLEAR" zeroes them first.
static void stats(const msg_t *m) {
  char line[240];
  if (!strcmp((const char *)m->data, "STATS CLEAR")) diag_clear();
  for (int i = 0; diag_format(i, line, sizeof line); i++) {
    reply(m->conn, "%s", line);
    vTaskDelay(pdMS_TO_TICKS(20));  // let the notification out before the next
  }
}

static void ota_task(void *arg) {
  static msg_t m;
  for (;;) {
    if (!xQueueReceive(queue, &m, portMAX_DELAY)) continue;
    switch (m.kind) {
      case M_DATA: data(&m); break;
      case M_BEGIN: begin(&m); break;
      case M_END: end(&m); break;
      case M_ABORT: stop(); break;
      case M_VERSION: version(&m); break;
      case M_STATS: stats(&m); break;
    }
  }
}

static int ota_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
  if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
  static msg_t m;  // NimBLE host task only
  uint16_t len = 0;
  if (ble_hs_mbuf_to_flat(ctxt->om, m.data, sizeof m.data - 1, &len)) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
  m.conn = conn;
  if (attr == ctrl_handle) {
    m.data[len] = 0;
    const char *s = (const char *)m.data;
    m.kind = !strncmp(s, "BEGIN", 5) ? M_BEGIN : !strcmp(s, "END") ? M_END : !strcmp(s, "ABORT") ? M_ABORT
           : !strcmp(s, "VERSION") ? M_VERSION : !strncmp(s, "STATS", 5) ? M_STATS : M_DATA;
    if (m.kind == M_DATA) return BLE_ATT_ERR_UNLIKELY;
    xQueueSend(queue, &m, pdMS_TO_TICKS(100));
    return 0;
  }
  if (len < 4) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
  m.kind = M_DATA;
  m.off = m.data[0] | m.data[1] << 8 | m.data[2] << 16 | (uint32_t)m.data[3] << 24;
  m.len = len - 4;
  memmove(m.data, m.data + 4, m.len);
  xQueueSend(queue, &m, 0);  // full: dropped; the host resends from the last ACK
  return 0;
}

const struct ble_gatt_svc_def ota_services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = &OTA_SVC.u,
     .characteristics = (struct ble_gatt_chr_def[]){
         {.uuid = &OTA_CTRL.u, .access_cb = ota_access, .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_NOTIFY,
          .val_handle = &ctrl_handle},
         {.uuid = &OTA_DATA.u, .access_cb = ota_access, .flags = BLE_GATT_CHR_F_WRITE_NO_RSP},
         {0}}},
    {0}};

void ota_init(void) {
  psa_crypto_init();
  ESP_ERROR_CHECK(esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "ota", &lock));
  queue = xQueueCreate(QUEUE_DEPTH, sizeof(msg_t));
  xTaskCreate(ota_task, "ota", 4096, NULL, 5, NULL);
}

void ota_on_disconnect(void) {
  static msg_t m = {.kind = M_ABORT};
  xQueueSend(queue, &m, pdMS_TO_TICKS(100));
}

bool ota_confirm_if_pending(bool scope_answered) {
  esp_ota_img_states_t st;
  if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) != ESP_OK ||
      st != ESP_OTA_IMG_PENDING_VERIFY)
    return true;
  if (!scope_answered) return false;
  ESP_LOGI(TAG, "new image passed its self-test: confirmed");
  return esp_ota_mark_app_valid_cancel_rollback() == ESP_OK;
}
