// An image for the FPGA kept in the data flash (dflash_layout.h DF_GW_*), from where the scope installs it by itself
// (gwinstall.c; docs/gateware.md "Install from the scope"). Hardware-free over dataflash.h. A host sends it in order, as
// it sends an update to the loader; the header is erased first and programmed last, once the whole image's CRC was
// right, so a transfer cut short leaves no image. Nothing is erased before stock's FAT says that its clusters there are free.
#ifndef GWSTORE_H
#define GWSTORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GWS_MAGIC 0x5747534FU  // "OSGW"
#define GWS_FORMAT 1U
#define GWS_HEAD 64U           // magic, format, length, CRC, build ID, VERSION, zeros, CRC-32 of the first 60: little endian
#define GWS_PUT_MAX 192U       // bytes in one gws_put
#define GWS_QUIET_MS 60000U    // without a gws_put: the transfer has failed, or it would hold up every install

struct gws_info {
    uint32_t len, crc;     // of the image
    uint32_t build;        // the gateware's BUILD and VERSION registers (docs/gateware-registers.md)
    uint32_t version;
};

enum gws_state {
    GWS_IDLE,
    GWS_BUSY,       // erasing or checking: gws_poll
    GWS_RECEIVING,  // waits for gws_put
    GWS_DONE,
    GWS_FAILED,     // gws_status().why
};

struct gws_status {
    enum gws_state state;
    const char *why;
    uint32_t done, total;  // progress, in bytes
    uint32_t next;         // the offset gws_put takes next
};

bool gws_info(struct gws_info *i);  // the stored image's header; false: none
void gws_status(struct gws_status *st);
bool gws_active(void);              // a transfer is under way
// What this unit has been through, each in its own sector and surviving a new image. Damaged or with another VALUE: not so
enum gws_mark {
    GWS_AREA,    // the area was blank when stock's volume couldn't be read: what is in it now is ours
    GWS_PROVEN,  // stock's image was written back from golden and checked (gwinstall.c); VALUE: its CRC
    GWS_IMAGE,   // the notes below are about the image with the CRC in VALUE; erased with every transfer
    GWS_CHOICE,  // gws_choose's sector
};
bool gws_marked(enum gws_mark m, uint32_t value);
bool gws_mark(enum gws_mark m, uint32_t value);  // true: it holds. Waits for an erase if old bytes are there: once per unit

// What gwauto.c did with an image, a byte each behind its GWS_IMAGE mark, so that none needs an erase
#define GWS_TRIES 3U
enum gws_note {
    GWS_TOLD = GWS_TRIES,  // a lasting refusal shown to the user
    GWS_NOT_TAKEN,         // shown: the FPGA started stock's image instead
    GWS_DARK,              // nothing answered after a power-on: stock's image put back
};
unsigned gws_tries(uint32_t crc);  // automatic installs begun
bool gws_try(uint32_t crc);        // one more; false: it couldn't be noted
bool gws_noted(uint32_t crc, enum gws_note n);
bool gws_note(uint32_t crc, enum gws_note n);

// The user's lasting choice against the automatic install (gwauto.h), kept here and not in the settings: it must outlive
// a refused or older record. A log of GWS_CHOICE marks, the last one counts, so a choice is one program and never an erase
enum gws_choice {
    GWS_AUTO,        // none, or ended
    GWS_HOLD,
    GWS_UNREADABLE,  // no data flash, or a damaged mark: a choice may stand there
};
enum gws_choice gws_choice(uint32_t *crc);  // CRC: of the image stored when it was made, 0 none
bool gws_choose(bool hold, uint32_t crc);   // written when it returns; false: it won't outlive the power

bool gws_read(uint32_t off, void *buf, size_t n);  // of the image; false outside it
void gws_forget(void);              // erases the header: the image turned out damaged

// A transfer: begin looks at stock's FAT and erases (poll), then put in order, end checks the CRC (poll) and writes the header
bool gws_begin(const struct gws_info *i);  // false: a bad length, or the data flash takes no writes. Ends an earlier one
bool gws_put(uint32_t off, const uint8_t *d, size_t n);  // false: out of order (nothing done) or the flash failed
bool gws_end(void);
void gws_poll(uint32_t now);  // every main-loop pass; an erase is polled, never waited for

#endif
