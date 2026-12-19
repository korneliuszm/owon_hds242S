// BLE firmware update service (docs/bridge-ota.md): protocol in ota.c, host side tools/c3update.py.
#pragma once
#include <stdbool.h>

#include "host/ble_gatt.h"

extern const struct ble_gatt_svc_def ota_services[];

void ota_init(void);           // before ble_gatts_add_svcs
void ota_on_disconnect(void);  // abort an update in progress
// After an update: true once this image is confirmed (or wasn't pending). Call when the scope answered.
bool ota_confirm_if_pending(bool scope_answered);
