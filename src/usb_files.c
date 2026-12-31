#include "usb_files.h"

#include <string.h>

#include "clock.h"
#include "dlog.h"
#include "log.h"
#include "logcsv.h"
#include "mlog.h"
#include "shots.h"
#include "vfat.h"
#include "waves.h"

_Static_assert(LOGCSV_METER_HEAD_MAX + MLOG_ROWS_MAX * LOGCSV_METER_LINE <= VFAT_METER_MAX, "the longest log fits its CSV's region");
_Static_assert(DLOG_VIEWS == VFAT_DLOGS, "a file for each decode log (and the running one)");
_Static_assert(DLOG_SECTORS_MAX * DLOG_SECTOR_BYTES <= VFAT_DLOG_MAX, "the longest decode log fits its file");
_Static_assert(MLOG_LOGS == VFAT_LOGS, "a CSV for each meter log");
_Static_assert(LOGCSV_WAVE_HEAD_MAX + WAVE_LEN_MAX * LOGCSV_WAVE_LINE_MAX <= VFAT_WAV_MAX, "a whole record fits a CSV's region");

static struct {
    struct usbfs_cfg cfg;
    struct vfat_snap snap;
    bool snapped, ejected, gone, gone_seen, changed;
    uint32_t sig, gone_at, now;
    // the shot being read: its index in the snapshot, and when it was last read
    int stream;
    uint32_t stream_t;
    // LOG.TXT: the view taken at the start of a read, and where the next sector of it begins
    struct log_view lv;
    bool lv_valid;
    uint32_t lv_next;
    // each meter log's first row, and each shot's waveform record
    uint32_t mfirst[VFAT_LOGS];
    struct wave_meta wm[VFAT_SHOTS];
    uint8_t wslot[VFAT_SHOTS];
} F;

static uint32_t signature(void) { return shots_signature() ^ waves_signature() * 0x9E3779B9U ^ mlog_signature() * 0x85EBCA6BU ^ dlog_signature() * 0xC2B2AE35U; }

static void end_stream(void) {
    if (F.stream >= 0) shots_stream_end();
    F.stream = -1;
}

static void snapshot(void) {
    memset(&F.snap, 0, sizeof F.snap);
    end_stream();
    unsigned n = shots_count();
    if (n > VFAT_SHOTS) n = VFAT_SHOTS;
    for (unsigned i = 0; i < n; i++) {
        struct shot_info si;
        if (!shots_info(i + 1U, &si)) continue;
        F.snap.seq[i] = si.seq;
        F.snap.size[VFAT_SHOT0 + i] = si.bytes;
        F.snap.when[VFAT_SHOT0 + i] = si.when;
        unsigned slot;
        if (waves_find(si.seq, si.ms, &F.wm[i], &slot)) {
            char head[LOGCSV_WAVE_HEAD_MAX];
            F.wslot[i] = (uint8_t)slot;
            F.snap.when[VFAT_WAV0 + i] = F.wm[i].when;
            F.snap.size[VFAT_WAV0 + i] = logcsv_wave_head(head, F.wm[i].chmask) + F.wm[i].len * logcsv_wave_width(F.wm[i].chmask);
        }
    }
    struct mlog_view mv[MLOG_LOGS];
    unsigned nl = mlog_list(mv);
    for (unsigned i = 0; i < nl; i++) {
        char head[LOGCSV_METER_HEAD_MAX];
        F.snap.mseq[i] = mv[i].session;
        F.mfirst[i] = mv[i].first;
        F.snap.when[VFAT_METER0 + i] = mv[i].start;
        F.snap.size[VFAT_METER0 + i] = logcsv_meter_head(head, mv[i].start) + mv[i].rows * LOGCSV_METER_LINE;
    }
    struct dlog_view dv[DLOG_VIEWS];
    unsigned nd = dlog_list(dv);
    for (unsigned i = 0; i < nd && i < VFAT_DLOGS; i++) {
        F.snap.dseq[i] = dv[i].session;
        F.snap.when[VFAT_DLOG0 + i] = dv[i].start;
        F.snap.size[VFAT_DLOG0 + i] = dv[i].sectors * DLOG_SECTOR_BYTES;
    }
    for (unsigned i = VFAT_INFO; i < VFAT_METER0; i++) F.snap.when[i] = clock_local_now(F.now);  // as of this list
    F.sig = signature();
    F.lv_valid = false;
    if (F.cfg.refresh) F.cfg.refresh();
    vfat_set(&F.snap, NULL, NULL, F.cfg.volume_id);  // the callback is set once, in usbfs_init
    F.snapped = true;
}

// --- file data -------------------------------------------------------------------------------------------------

static bool read_shot(unsigned i, uint32_t off, uint8_t *dst, uint32_t n) {
    if (F.stream != (int)i) {
        end_stream();
        unsigned k = 0, count = shots_count();
        for (unsigned j = 1; j <= count; j++) {  // by number: a Save since the snapshot moved the list
            struct shot_info si;
            if (shots_info(j, &si) && si.seq == F.snap.seq[i]) k = j;
        }
        if (!k || !shots_stream_begin(k) || shots_stream_len() != F.snap.size[VFAT_SHOT0 + i]) {
            end_stream();
            return false;  // recycled, or no longer what the directory says
        }
        F.stream = (int)i;
    }
    F.stream_t = F.now;
    return shots_read(off, dst, n);
}

// The CSV files: a header line, then lines of one width made from the stored rows. LINE(i, buf) makes data line I.
static bool csv_read(uint32_t off, uint8_t *dst, uint32_t n, const char *head, uint32_t head_len, uint32_t width,
                     bool (*line)(uint32_t i, char *buf, void *arg), void *arg) {
    char buf[LOGCSV_WAVE_LINE_MAX > LOGCSV_METER_LINE ? LOGCSV_WAVE_LINE_MAX : LOGCSV_METER_LINE];
    while (n) {
        uint32_t k;
        if (off < head_len) {
            k = head_len - off < n ? head_len - off : n;
            memcpy(dst, head + off, k);
        } else {
            uint32_t i = (off - head_len) / width, at = (off - head_len) % width;
            if (!line(i, buf, arg)) return false;
            k = width - at < n ? width - at : n;
            memcpy(dst, buf + at, k);
        }
        dst += k;
        off += k;
        n -= k;
    }
    return true;
}

static bool meter_line(uint32_t i, char *buf, void *arg) {
    unsigned m = *(const unsigned *)arg;
    uint32_t tenths;
    enum meter_func f;
    float v;
    if (!mlog_row(F.snap.mseq[m], F.mfirst[m] + i, &tenths, &f, &v)) return false;
    logcsv_meter_line(buf, tenths, f, v);
    return true;
}

static bool wave_line(uint32_t i, char *buf, void *arg) {
    unsigned w = *(const unsigned *)arg;
    const struct wave_meta *m = &F.wm[w];
    float volts[2] = {0, 0};
    for (unsigned c = 0, k = 0; c < 2; c++) {
        if (!(m->chmask & (1U << c))) continue;
        int8_t count;
        if (!waves_read(F.wslot[w], m, k++, i, &count, 1)) return false;
        volts[c] = (float)(count - m->pos[c]) * m->vdiv[c] / 25.0f;
    }
    logcsv_wave_line(buf, m->chmask, ((float)i - m->trig) / m->rate, volts);
    return true;
}

static bool fs_read(void *ctx, unsigned file, uint32_t off, uint8_t *dst, uint32_t n) {
    (void)ctx;
    struct tw w;
    switch (file) {
    case VFAT_INFO:
    case VFAT_SETTINGS:
        tw_init(&w, dst, off, n);
        (file == VFAT_INFO ? F.cfg.info : F.cfg.settings)(&w);
        tw_pad(&w, file == VFAT_INFO ? VFAT_INFO_SIZE : VFAT_SETTINGS_SIZE);
        return true;
    case VFAT_LOG: {
        if (off == 0 || !F.lv_valid || off != F.lv_next) {
            log_view(&F.lv);
            F.lv_valid = true;
        }
        uint32_t k = log_view_read(&F.lv, off, dst, n);
        for (uint32_t i = k; i < n; i++) dst[i] = off + i == VFAT_LOG_SIZE - 1U ? '\n' : ' ';
        F.lv_next = off + n;
        return true;
    }
    case VFAT_CAL:
        memcpy(dst, F.cfg.cal + off, n);
        return true;
    default: {
        if (file < VFAT_SHOT0) {
            unsigned m = file - VFAT_METER0;
            char head[LOGCSV_METER_HEAD_MAX];
            uint32_t hl = logcsv_meter_head(head, F.snap.when[file]);
            return csv_read(off, dst, n, head, hl, LOGCSV_METER_LINE, meter_line, &m);
        }
        if (file < VFAT_WAV0) return read_shot(file - VFAT_SHOT0, off, dst, n);
        if (file >= VFAT_DLOG0) return dlog_read_bytes(F.snap.dseq[file - VFAT_DLOG0], off, dst, n);
        unsigned w = file - VFAT_WAV0;
        char head[LOGCSV_WAVE_HEAD_MAX];
        uint32_t hl = logcsv_wave_head(head, F.wm[w].chmask);
        return csv_read(off, dst, n, head, hl, logcsv_wave_width(F.wm[w].chmask), wave_line, &w);
    }
    }
}

// --- the medium ------------------------------------------------------------------------------------------------

static enum msc_media op_media(void *ctx) {
    (void)ctx;
    if (F.ejected) return MSC_ABSENT;
    if (F.gone) {
        uint32_t away = F.now - F.gone_at;
        if (away < USBFS_GONE_MS || (!F.gone_seen && away < USBFS_LOOSE_MS)) {
            F.gone_seen = true;
            return MSC_ABSENT;
        }
        F.gone = false;
        snapshot();
        return MSC_CHANGED;
    }
    if (!F.snapped) snapshot();
    if (F.changed) {
        F.changed = false;
        return MSC_CHANGED;
    }
    return MSC_READY;
}

static uint32_t op_sectors(void *ctx) {
    (void)ctx;
    return vfat_sectors();
}

static bool op_read(void *ctx, uint32_t lba, uint8_t *dst) {
    (void)ctx;
    return vfat_read_sector(lba, dst);
}

static void op_eject(void *ctx, bool load) {
    (void)ctx;
    if (load && F.ejected) {
        F.ejected = false;
        F.changed = true;
        F.snapped = false;
    } else if (!load) {
        F.ejected = true;
        end_stream();
    }
}

static const struct msc_ops ops = {op_media, op_sectors, op_read, op_eject, NULL};

const struct msc_ops *usbfs_ops(void) { return &ops; }

void usbfs_init(const struct usbfs_cfg *cfg) {
    memset(&F, 0, sizeof F);
    F.cfg = *cfg;
    F.stream = -1;
    vfat_set(&F.snap, fs_read, NULL, cfg->volume_id);
}

void usbfs_reset(void) {
    end_stream();
    F.snapped = F.ejected = F.gone = F.gone_seen = F.changed = false;
    F.lv_valid = false;
}

void usbfs_poll(uint32_t now, uint32_t last_cmd, bool busy) {
    F.now = now;
    if (F.stream >= 0 && now - F.stream_t > USBFS_STREAM_MS && !busy) end_stream();
    if (F.snapped && !F.gone && !F.ejected && !busy && now - last_cmd >= USBFS_QUIET_MS && signature() != F.sig) {
        end_stream();
        F.gone = true;
        F.gone_seen = false;
        F.gone_at = now;
        log_printf("usb drive: medium away for changed files");  // macOS ignores it: docs/todo.md
    }
}
