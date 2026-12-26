// The files of the USB drive (vfat.c) from the firmware's data, and when the drive says its medium changed. Hardware-free
// over shots.h, waves.h, mlog.h, log.h and the callbacks below (tests/test_usb_files.c). docs/internals.md "Composite USB".
//
// Files: INFO.TXT, SETTINGS.TXT and LOG.TXT are made when read (fixed sizes, space padded: they are live and a host may
// show a stale or torn copy), CAL.BIN is the per-unit flash pages, SHOTnnnn.PNG each Save slot as stored, WAVnnnn.CSV its
// waveform record and METERnnn.CSV each meter log (up to 20), all made from the stored rows when read (logcsv.h).
// The directory of one mount is a snapshot: a running log shows the rows it had then. When the list of shots or records
// changes, or a log starts or ends, the drive reports no medium for a moment and then a medium change, which hosts take as
// an eject and a new disk: no host ever sees a directory that changed under it.
#ifndef USB_FILES_H
#define USB_FILES_H

#include <stdbool.h>
#include <stdint.h>

#include "msc.h"
#include "textwin.h"

struct usbfs_cfg {
    const uint8_t *cal;                // VFAT_CAL_SIZE bytes: boardmap.h calbin, read only
    void (*info)(struct tw *w);        // INFO.TXT's text
    void (*settings)(struct tw *w);    // SETTINGS.TXT's text
    void (*refresh)(void);             // at each new snapshot (may be NULL)
    uint32_t volume_id;
};

#define USBFS_QUIET_MS 500U   // no command this long before the medium is taken away for a changed list
#define USBFS_GONE_MS 1500U   // how long it stays away (until a command saw it, at least)
#define USBFS_LOOSE_MS 4000U  // away this long and nobody asked: back without the notice (the host only sees the change)
#define USBFS_STREAM_MS 200U  // a shot's slot is let go this long after its last read (a Save waits for no reader)

void usbfs_init(const struct usbfs_cfg *cfg);
void usbfs_reset(void);  // bus reset, configuration, BOT reset: the next command starts a new mount
const struct msc_ops *usbfs_ops(void);
// Main loop: LAST_CMD is msc_last_activity(), BUSY msc_busy(). Takes the medium away when the list has changed and the host is quiet
void usbfs_poll(uint32_t now, uint32_t last_cmd, bool busy);

#endif
