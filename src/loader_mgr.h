// The main image's side of loader updates (docs/loader-and-updates.md): keeps the loader slots as new as the
// loader this image carries, at a quiet moment after boot or on request, and tells what it knows over SCPI.
#ifndef LOADER_MGR_H
#define LOADER_MGR_H

#include <stdbool.h>
#include <stdint.h>

void loader_mgr_register(void);  // :SYSTem:LOADer:UPDate, :SYSTem:LOADer:SLOTs?, :DEBug:LOADer:CUT
bool loader_mgr_ready(void);     // a loader slot boots: :SYSTem:LOADer has somewhere to go
// Stage 0's tag is new enough for this board (boardmap.h stage0_version): only then are slots written (an older one judges other slot addresses)
bool loader_mgr_stage0_ok(void);
// About's line: "Loader V21 A, V21 B", "-" for a slot that is empty or fails its checks (reads both slots' CRC)
void loader_mgr_about(char *out, unsigned size);
// Every main-loop pass. QUIET: no key held, no reply going out, no power box (a write stalls the CPU for
// seconds). The write waits for the cell above LOADER_MIN_MV or a configured USB host.
void loader_mgr_poll(uint32_t now, bool quiet, int battery_mv, bool usb_power);

// At boot, the mailbox words the loader left (MAILBOX_FROM_A/_B and the complement): the slot never to rewrite
void loader_mgr_mailbox(uint32_t word, uint32_t check);
void loader_mgr_reset(void);  // forgets this boot's state (tests: a new boot)
extern const uint8_t *loader_mgr_mem;  // flash from OURS_BASE as the CPU reads it; tests replace it

#define LOADER_MIN_MV 3750  // above powermgr.h's warning (3800) would be too strict on a lightly loaded cell

#endif
