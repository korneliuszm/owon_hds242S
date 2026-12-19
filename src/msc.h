// USB mass storage, bulk-only transport and the SCSI subset a read-only drive needs (INQUIRY, TEST UNIT READY, REQUEST
// SENSE, READ CAPACITY(10), READ FORMAT CAPACITIES, READ(6) and READ(10), MODE SENSE(6) and (10), PREVENT ALLOW MEDIUM
// REMOVAL, START STOP UNIT; every write is refused as write-protected). Hardware-free: usb_comp.c moves the packets
// (msc_out and msc_in run in the interrupt, msc_poll in the main loop); tests/test_msc.c drives it as a host would.
#ifndef MSC_H
#define MSC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MSC_SECTOR 512U
#define MSC_BUF 512U  // the work buffer given to msc_init: a sector, also the small replies

enum msc_media { MSC_READY, MSC_ABSENT, MSC_CHANGED };  // CHANGED: ready, and the medium changed since the last call

struct msc_ops {
    enum msc_media (*media)(void *ctx);
    uint32_t (*sectors)(void *ctx);
    bool (*read)(void *ctx, uint32_t lba, uint8_t *dst);  // MSC_SECTOR bytes
    void (*eject)(void *ctx, bool load);                   // START STOP UNIT with LoEj: unload (false) or load
    void *ctx;
};

void msc_init(const struct msc_ops *ops, uint8_t *buf);  // BUF: MSC_BUF bytes, in use only while msc_busy()
void msc_reset(void);  // bus reset, configuration and BOT reset recovery: back to waiting for a command block

// Interrupt context. OUT packet from the host; the next IN packet (n = 0 is a zero-length packet), or -1 when none is due
void msc_out(const uint8_t *pkt, unsigned n);
int msc_in(uint8_t *pkt);

// Main loop. BUFFER_FREE: no other reply is using the shared buffer, so a waiting command may start. Returns true while
// the IN endpoint has something to send that it did not have before (the caller starts it if the endpoint is idle).
bool msc_poll(uint32_t now_ms, bool buffer_free);

bool msc_busy(void);      // a command is in progress (the buffer is the drive's)
bool msc_wants_out(void); // the OUT endpoint should be armed for a command block
bool msc_in_ready(void);  // msc_in would return a packet
bool msc_halt_in(void);   // the IN / OUT endpoint is to be stalled (until the host clears it or resets)
bool msc_halt_out(void);
void msc_halt_cleared(bool in);  // the host cleared that endpoint's halt
uint32_t msc_last_activity(void);  // ms of the last command block (the media change waits for quiet)

#endif
