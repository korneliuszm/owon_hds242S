#include "gwinstall.h"

#include <stddef.h>

#include "crc32.h"
#include "fpgaflash.h"
#include "gwstore.h"

#define PIECE 256U
#define PIECES 4U  // of the stored image summed in one poll
#define PUTS 2U    // and put into the FPGA's flash: about 4 ms with its programs

// The stored image summed, golden summed, the primary image summed (to copy it, or to see if there is nothing to do),
// the copy to golden, the proof (stock's image written from golden, then summed), the primary slot emptied, filled and
// checked; or golden copied back
enum phase {
    P_STORED, P_GOLDEN, P_IS_STOCK, P_KEEP, P_PROVE, P_PROVEN, P_SAME, P_ERASE, P_FILL, P_CHECK, P_WAS_STOCK, P_RESTORE, P_N
};
// Permille at each one's end
static const uint16_t ends[P_N] = {30, 60, 90, 300, 540, 560, 90, 750, 970, 1000, 100, 1000};

static struct {
    const char *(*blocked)(void);
    uint32_t stock_crc;
    struct gwi_status st;
    enum phase phase;
    int from;  // permille at the phase's start
    struct gws_info img;
    uint32_t at, sum;
} G;

void gwi_init(const char *(*blocked)(void), uint32_t stock_crc) {
    G.blocked = blocked;
    G.stock_crc = stock_crc;
    G.st = (struct gwi_status){.msg = ""};
}

bool gwi_active(void) { return G.st.state == GWI_BUSY; }
void gwi_status(struct gwi_status *st) { *st = G.st; }

static void finish(enum gwi_state s, const char *msg) {
    G.st.state = s;
    G.st.msg = msg;
}

static void refuse(const char *msg) {
    G.st.lasting = true;
    finish(GWI_FAILED, msg);
}

static void enter(enum phase p, bool started) {
    G.from = G.st.permille;
    G.phase = p;
    if (!started) finish(GWI_FAILED, "FPGA flash busy or unknown");
}

const char *gwi_start(enum gwi_target t) {
    if (gwi_active() || ff_active() || gws_active()) return "Another job is running";
    const char *why = G.blocked();
    if (why) return why;
    if (t == GWI_FREEHDS) {
        if (!gws_info(&G.img)) return "No FPGA image stored";
        if (G.img.version != GWI_MAP_VERSION) return "Image needs other firmware";
    }
    G.st = (struct gwi_status){.state = GWI_BUSY, .target = t, .msg = ""};
    G.at = G.sum = 0;
    if (t == GWI_FREEHDS) enter(P_STORED, true);
    else enter(P_WAS_STOCK, ff_crc(FF_PRIMARY, FF_SLOT));
    return gwi_active() ? NULL : G.st.msg;
}

static void stored_step(void) {
    uint8_t b[PIECE];
    for (unsigned i = 0; i < PIECES && G.at < G.img.len; i++) {
        uint32_t n = G.img.len - G.at < PIECE ? G.img.len - G.at : PIECE;
        (void)gws_read(G.at, b, n);
        G.sum = crc32(G.sum, b, n);
        G.at += n;
    }
    G.st.permille = (int)(G.at / 256U * ends[P_STORED] / (G.img.len / 256U));
    if (G.at < G.img.len) return;
    if (G.sum != G.img.crc) {  // forgotten, so that a host sends it again
        gws_forget();
        return finish(GWI_FAILED, "Stored image bad: send again");
    }
    enter(P_GOLDEN, ff_crc(FF_GOLDEN, FF_SLOT));
}

// The next pieces, in the order ff_put wants them
static void fill_step(const struct ff_status *f) {
    uint8_t b[FF_PUT_MAX];
    uint32_t next = f->next, done = f->done;
    for (unsigned i = 0; i < PUTS && done < G.img.len; i++) {
        uint32_t end = next < FF_HEAD ? FF_HEAD : next < FF_SECTOR ? FF_SECTOR : G.img.len;
        if (end > G.img.len) end = G.img.len;
        uint32_t n = end - next < sizeof b ? end - next : (uint32_t)sizeof b;
        struct ff_status after;
        bool ok = gws_read(next, b, n) && ff_put(next, b, n);
        ff_status(&after);
        if (!ok) return finish(GWI_FAILED, "Write failed: install again");
        next = after.next;
        done = after.done;
    }
    if (done == G.img.len) enter(P_CHECK, ff_end());
}

static const char *failure(void) {
    switch (G.phase) {
    case P_KEEP: return "Keeping stock's image failed";
    case P_PROVE:
    case P_PROVEN: return "Proof failed, stock still runs";
    case P_RESTORE: return "No good copy of stock's image";
    default: return "Write failed: install again";
    }
}

static void job_done(const struct ff_status *f) {
    bool stock = f->crc == G.stock_crc;
    switch (G.phase) {
    case P_GOLDEN:  // good already, whatever a cut-short install left in the primary slot
        if (stock && !gws_marked(GWS_PROVEN, G.stock_crc)) enter(P_PROVE, ff_prove(G.stock_crc));
        else if (stock) enter(P_SAME, ff_crc(FF_PRIMARY, G.img.len));
        else enter(P_IS_STOCK, ff_crc(FF_PRIMARY, FF_SLOT));
        return;
    case P_IS_STOCK:
        if (!stock) return refuse("No known stock image to keep");
        return enter(P_KEEP, ff_keep(G.stock_crc));
    case P_KEEP: return enter(P_PROVE, ff_prove(G.stock_crc));  // golden is new: proven again, whatever the mark says
    case P_PROVE: return enter(P_PROVEN, ff_crc(FF_PRIMARY, FF_SLOT));
    case P_PROVEN:
        if (!stock) return refuse(failure());
        (void)gws_mark(GWS_PROVEN, G.stock_crc);  // if it doesn't take, the next install proves it again
        return enter(P_ERASE, ff_begin(G.img.len, G.img.crc, G.stock_crc));
    case P_SAME:
        if (f->crc == G.img.crc) return finish(GWI_DONE, "Image installed already");
        return enter(P_ERASE, ff_begin(G.img.len, G.img.crc, G.stock_crc));
    case P_CHECK: return finish(GWI_DONE, "FreeHDS's image installed");
    case P_WAS_STOCK:
        if (stock) return finish(GWI_DONE, "Stock's FPGA image is in place");
        return enter(P_RESTORE, ff_restore(G.stock_crc));
    default: return finish(GWI_DONE, "Stock's FPGA image is back");
    }
}

void gwi_poll(void) {
    if (!gwi_active()) return;
    if (G.phase == P_STORED) return stored_step();
    struct ff_status f;
    ff_status(&f);
    if (f.state == FF_RECEIVING && G.phase == P_ERASE) {
        G.st.permille = ends[P_ERASE];
        enter(P_FILL, true);
    }
    if (f.total) {
        G.st.permille = G.from + (int)(f.done / 256U) * (ends[G.phase] - G.from) / (int)(f.total / 256U + 1U);
    }
    if (f.state == FF_BUSY) return;
    if (f.state == FF_RECEIVING) return fill_step(&f);
    if (f.state == FF_DONE) return job_done(&f);
    if (G.phase == P_PROVE) return refuse(failure());
    finish(GWI_FAILED, failure());
}
