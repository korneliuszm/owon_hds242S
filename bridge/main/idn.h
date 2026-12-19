// The identities the OTA self-test accepts from the scope (docs/bridge-ota.md): stock "OWON,HDS25S,<serial>,V8.8.0", the open
// firmware "FreeHDS,HDS25S,<serial>,<version>" (named OpenScopemeter until 2026-12-01, OpenHDS until 2026-12-04: units
// not yet updated still say so); its loader answers "FreeHDS,HDS25S,<serial>,loader V<n> slot <A|B>". No "OpenOSC," form
// is ours (2026-12-11's brief one was reverted). Hardware-free: bridge/test/test_idn.c.
#pragma once
#include <stdbool.h>
#include <string.h>

static inline bool idn_ok(const char *s) {
  return strstr(s, "OWON,HDS") || strstr(s, "FreeHDS,HDS") || strstr(s, "OpenHDS,HDS") || strstr(s, "OpenScopemeter,HDS");
}
