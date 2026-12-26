// The USB drive end to end on the host: real shots.c, mlog.c and waves.c on the fake data flash, usb_files.c, vfat.c and
// msc.c; a host model reads the volume as a FAT16 disk through READ(10) (its own small reader), so a mount shows what a
// computer would: the files, their bytes, the medium change when a Save changes the list, a recycled slot refused, the
// shot's slot let go after reading, the meter log and a waveform record as CSV.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FD_BYTE_NS 267
#include "crc32.h"
#include "clock.h"
#include "dlog.h"
#include "dataflash.h"
#include "fake_dataflash.h"
#include "log.h"
#include "logcsv.h"
#include "mlog.h"
#include "msc.h"
#include "png_enc.h"
#include "scrpng.h"
#include "shots.h"
#include "usb_files.h"
#include "vfat.h"
#include "waves.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static uint32_t clock_ms;
uint32_t board_millis(void) { return clock_ms; }

// --- the fake screen read-back (as test_shots.c) -----------------------------------------------------------------
static uint16_t pal13[13], pal16[16], scr[PNG_H * PNG_W];
static const uint16_t PAL_CD = 0x9CD3;
static uint16_t pal_cd(void) { return PAL_CD; }
static uint8_t rbuf[8000];
int8_t *deep_buffer(void) { return (int8_t *)rbuf; }
static unsigned hw_blk, hw_rd;
static void fh_begin(void) {}
static bool fh_trigger(unsigned b) {
    hw_blk = b;
    hw_rd = 0;
    return true;
}
static void fh_pixels(uint16_t *px, unsigned n) {
    memcpy(px, &scr[hw_blk * 1920U + hw_rd], n * 2U);
    hw_rd += n;
}
static void fh_end(void) {}
static const struct scrpng_hw fake_hw = {fh_begin, fh_trigger, fh_pixels, fh_end};

static void make_screen(unsigned seed) {
    pal16[0] = 0;
    pal16[1] = 0xFFFF;
    for (unsigned i = 0; i < 13; i++) pal16[2 + i] = pal13[i];
    pal16[15] = PAL_CD;
    unsigned st = seed * 2654435761U + 1U;
    for (unsigned y = 0; y < PNG_H; y++) {
        for (unsigned x = 0; x < PNG_W; x++) {
            unsigned c = (y < 19 || y > 220) ? 2U + seed % 5U : (x / 40U + y / 25U + seed) % 3U ? 0U : 9U;
            if (seed >= 200U) {
                st = st * 1103515245U + 12345U;
                c = (st >> 16) & 15U;
            }
            scr[y * PNG_W + x] = pal16[c];
        }
    }
}

static bool host_polls;  // a host that sends a TEST UNIT READY every 100 ms, as the main loop passes
static bool in_cmd;      // between its own commands only
static bool tur(void);
static struct mlog_sample msmp = {true, false, METER_DCV, 1.5f};
static void tick1(void) {
    fd.now_ns += 1000000U;
    clock_ms = (uint32_t)(fd.now_ns / 1000000U);
    shots_poll(clock_ms);
    waves_poll(waves_busy() && !shots_busy(), false);  // the record after its shot, as logs_app.c
    mlog_poll(clock_ms, &msmp);
    dlog_poll(clock_ms);
}

// The stopped record the waveform reader gives
static int8_t count_of(int ch, unsigned i) { return (int8_t)((int)((i * 3U + (unsigned)ch * 50U) % 200U) - 100); }
static int rec_read(int ch, int8_t *dst, unsigned n) {
    for (unsigned i = 0; i < n; i++) dst[i] = count_of(ch, i);
    return (int)n;
}
static void pass(void);

// --- the firmware's side -------------------------------------------------------------------------------------------
static uint8_t cal[VFAT_CAL_SIZE];
static void txt_info(struct tw *w) { tw_kv(w, "device", "test"); tw_kvu(w, "n", 12345); }
static void txt_settings(struct tw *w) {
    tw_kv(w, "timebase", "1.0ms");
    tw_kvi(w, "x", -7);
    for (unsigned i = 0; i < 60; i++) tw_kvu(w, "a_long_settings_key", 100000U + i);  // more text than the scope writes
    tw_kv(w, "colours", "high_contrast");
}
static unsigned refreshes;
static void refresh(void) { refreshes++; }
static uint8_t buf[MSC_BUF];

static uint32_t tick(uint32_t ms) {  // time passes in main-loop passes of 1 ms
    for (uint32_t i = 0; i < ms; i++) {
        tick1();
        usbfs_poll(clock_ms, msc_last_activity(), msc_busy());
        if (host_polls && !in_cmd && clock_ms % 100U == 0) {
            host_polls = false;
            tur();
            host_polls = true;
        }
    }
    return clock_ms;
}
static void pass(void) { tick(1); }
static void idle(void) {
    for (unsigned n = 0; (shots_active() || waves_active() || waves_busy()) && n < 100000; n++) pass();
}
static void save(unsigned seed, const char *name) {
    make_screen(seed);
    CHECK(shots_request(name, clock_ms));
    for (unsigned n = 0; shots_busy() && n < 100000; n++) pass();
    idle();
}

// --- the host's side: SCSI over the transport, then a FAT16 reader ----------------------------------------------------
static uint8_t status;
static uint32_t got;
static uint8_t data[70000];
#define DATA_LBA 327U

static void scsi(const uint8_t *cb, unsigned len, uint32_t host_len) {
    uint8_t cbw[31] = {'U', 'S', 'B', 'C', 1};
    for (int i = 0; i < 4; i++) cbw[8 + i] = (uint8_t)(host_len >> (8 * i));
    cbw[12] = 0x80;
    cbw[14] = (uint8_t)len;
    memcpy(cbw + 15, cb, len);
    got = 0;
    status = 99;
    in_cmd = true;
    msc_out(cbw, 31);
    for (unsigned guard = 0; guard < 100000 && status == 99; guard++) {
        tick(1);
        msc_poll(clock_ms, true);
        uint8_t pkt[64];
        int n;
        while ((n = msc_in(pkt)) >= 0) {
            if (n == 13 && pkt[0] == 'U' && pkt[1] == 'S' && pkt[2] == 'B' && pkt[3] == 'S') status = pkt[12];
            else {
                memcpy(data + got, pkt, (size_t)n);
                got += (uint32_t)n;
            }
        }
        if (msc_halt_in()) msc_halt_cleared(true);
    }
    in_cmd = false;
}

static bool tur(void) {
    uint8_t cb[6] = {0};
    scsi(cb, 6, 0);
    return status == 0;
}

static bool sense_is(uint8_t key, uint8_t asc) {
    uint8_t cb[6] = {0x03, 0, 0, 0, 18, 0};
    scsi(cb, 6, 18);
    return status == 0 && got == 18 && data[2] == key && data[12] == asc;
}

static bool read_sectors(uint32_t lba, uint32_t n, uint8_t *dst) {
    uint8_t cb[10] = {0x28, 0, (uint8_t)(lba >> 24), (uint8_t)(lba >> 16), (uint8_t)(lba >> 8), (uint8_t)lba, 0, (uint8_t)(n >> 8), (uint8_t)n, 0};
    scsi(cb, 10, n * 512);
    if (status != 0 || got != n * 512) return false;
    memcpy(dst, data, got);
    return true;
}

// a mounted FAT16 volume of one read-only directory
struct entry {
    char name[13];
    uint32_t first, size;
    uint16_t date, time;  // written
};
static struct entry dir[50];
static unsigned ndir;
static uint8_t fat[159 * 512];

static bool mount(void) {
    uint8_t b[512];
    if (!read_sectors(0, 1, b) || b[510] != 0x55 || b[511] != 0xAA) return false;
    if (b[13] != 16 || memcmp(b + 54, "FAT16   ", 8) != 0) return false;
    for (unsigned k = 0; k < 159; k += 53) {
        if (!read_sectors(1 + k, 53, fat + k * 512U)) return false;
    }
    static uint8_t root[8 * 512];
    if (!read_sectors(319, 8, root)) return false;
    ndir = 0;
    for (unsigned i = 0; i < 128 && root[i * 32]; i++) {
        const uint8_t *e = root + i * 32;
        if (e[11] == 8) continue;
        struct entry *d = &dir[ndir++];
        unsigned k = 0;
        for (unsigned j = 0; j < 8 && e[j] != ' '; j++) d->name[k++] = (char)e[j];
        d->name[k++] = '.';
        for (unsigned j = 8; j < 11 && e[j] != ' '; j++) d->name[k++] = (char)e[j];
        d->name[k] = 0;
        d->first = e[26] | (unsigned)e[27] << 8;
        d->time = (uint16_t)(e[22] | e[23] << 8);
        d->date = (uint16_t)(e[24] | e[25] << 8);
        d->size = e[28] | (uint32_t)e[29] << 8 | (uint32_t)e[30] << 16 | (uint32_t)e[31] << 24;
    }
    return true;
}

static struct entry *find(const char *name) {
    for (unsigned i = 0; i < ndir; i++) {
        if (strcmp(dir[i].name, name) == 0) return &dir[i];
    }
    return NULL;
}

static unsigned fat16(unsigned n) { return fat[2 * n] | (unsigned)fat[2 * n + 1] << 8; }

static bool read_file(const char *name, uint8_t *out, uint32_t *size) {
    struct entry *e = find(name);
    if (!e) return false;
    *size = e->size;
    uint32_t done = 0;
    for (unsigned c = e->first; e->size && done < e->size; c = fat16(c)) {
        static uint8_t s[8192];
        if (!read_sectors(DATA_LBA + (c - 2) * 16U, 16, s)) return false;
        uint32_t n = e->size - done < 8192 ? e->size - done : 8192;
        memcpy(out + done, s, n);
        done += n;
        if (fat16(c) >= 0xFFF8) break;
    }
    return done == e->size;
}

static uint8_t file[320000];

int main(void) {
    for (unsigned i = 0; i < 13; i++) pal13[i] = (uint16_t)(0x1111U * (i + 1U));
    for (unsigned i = 0; i < sizeof cal; i++) cal[i] = (uint8_t)(i * 5U + (i >> 8));
    fd_reset();
    fd.prog_us = 700;
    fd.erase_us = 25000;
    df_init(&fd_bus);
    CHECK(df_open() == DF_READY);
    shots_init(&fake_hw, rbuf, pal13, pal_cd);
    mlog_init();
    dlog_set_clock(fd_us);
    dlog_init();
    waves_init(rec_read, (int8_t *)rbuf);
    idle();

    struct usbfs_cfg cfg = {cal, txt_info, txt_settings, refresh, 0xCAFE0001U};
    usbfs_init(&cfg);
    msc_init(usbfs_ops(), buf);
    msc_reset();
    usbfs_reset();
    log_printf("first line");
    log_printf("second line");

    // a first mount without shots: the four files, each right
    CHECK(tur() && refreshes == 1);
    CHECK(mount() && ndir == 4);
    uint32_t size;
    CHECK(read_file("INFO.TXT", file, &size) && size == 1024 && memcmp(file, "device=test\nn=12345\n", 20) == 0);
    CHECK(file[1022] == ' ' && file[1023] == '\n');
    CHECK(read_file("SETTINGS.TXT", file, &size) && size == VFAT_SETTINGS_SIZE && memcmp(file, "timebase=1.0ms\nx=-7\n", 20) == 0);
    file[size] = 0;
    CHECK(strstr((char *)file, "\ncolours=high_contrast\n") && file[size - 2] == ' ' && file[size - 1] == '\n');  // the last line is whole
    CHECK(read_file("CAL.BIN", file, &size) && size == 12288 && memcmp(file, cal, sizeof cal) == 0);
    CHECK(read_file("LOG.TXT", file, &size) && size == 2048 && strstr((char *)file, "first line") && strstr((char *)file, "second line"));
    CHECK(file[2047] == '\n' && file[2046] == ' ');
    CHECK(!find("SHOT0001.PNG"));

    // three Saves while the host polls: the mounted volume does not change; once it is quiet the medium is gone, then new
    host_polls = true;
    save(1, "OSC");
    save(2, "DMM");
    save(201, "AG");  // noise: the largest PNG
    CHECK(shots_count() == 3);
    tick(100);
    CHECK(tur());  // still the same mount: ready, no notice
    CHECK(mount() && ndir == 4);
    host_polls = false;
    tick(USBFS_QUIET_MS + 10);  // quiet: the list has changed, the medium goes
    CHECK(!tur() && sense_is(2, 0x3A));
    CHECK(!tur());  // still away
    tick(USBFS_GONE_MS);
    CHECK(!tur() && sense_is(6, 0x28));  // back, changed: the notice once
    CHECK(tur() && refreshes == 2);
    CHECK(mount() && ndir == 7);
    struct shot_info si;
    for (unsigned n = 1; n <= 3; n++) {
        char name[16];
        CHECK(shots_info(n, &si));
        snprintf(name, sizeof name, "SHOT%04u.PNG", (unsigned)si.seq);
        uint8_t truth[PNG_FILE_MAX + 100];
        CHECK(shots_stream_begin(n) && shots_stream_len() == si.bytes && shots_read(0, truth, si.bytes));
        shots_stream_end();
        CHECK(read_file(name, file, &size) && size == si.bytes && memcmp(file, truth, size) == 0);
        CHECK(memcmp(file, "\x89PNG\r\n\x1a\n", 8) == 0);
        printf("  %s %u bytes\n", name, (unsigned)size);
    }
    CHECK(find("SHOT0003.PNG")->size > 30000);

    // the slot of a file being read is held, and let go soon after the last read
    CHECK(shots_info(1, &si));
    tick(USBFS_STREAM_MS + 20);
    make_screen(7);
    CHECK(shots_request("X", clock_ms));  // nothing holds a slot: a Save is taken
    for (unsigned n = 0; shots_busy() && n < 100000; n++) tick(1);
    idle();

    // many Saves while mounted: the oldest file's slot is recycled, reading it fails with a medium error, the rest read
    CHECK(tur() && mount());
    host_polls = true;
    for (unsigned i = 0; i < 20; i++) {
        make_screen(10 + i);
        while (!shots_request("Y", clock_ms)) tick(1);
        for (unsigned n = 0; shots_busy() && n < 100000; n++) tick(1);
        idle();
    }
    host_polls = false;
    CHECK(shots_count() == 20);
    uint32_t seq_old = find("SHOT0001.PNG") ? 1 : 0;
    CHECK(seq_old == 1);
    CHECK(!read_file("SHOT0001.PNG", file, &size));
    CHECK(sense_is(3, 0x11));
    CHECK(shots_signature() != 0);
    // the list is a new one: after a quiet time the medium changes and the new list reads whole
    tick(USBFS_QUIET_MS + 10);
    CHECK(!tur());
    tick(USBFS_GONE_MS);
    CHECK(!tur() && sense_is(6, 0x28) && tur() && mount() && ndir == 4 + 20);
    CHECK(!find("SHOT0001.PNG"));
    for (unsigned i = 0; i < ndir; i++) {
        if (strncmp(dir[i].name, "SHOT", 4) == 0) CHECK(read_file(dir[i].name, file, &size) && memcmp(file, "\x89PNG", 4) == 0);
    }

    // a host that never asks while the medium is away gets it back with the notice only
    host_polls = true;
    save(3, "Z");
    host_polls = false;
    tick(USBFS_QUIET_MS + 10);
    tick(USBFS_LOOSE_MS + 10);
    CHECK(!tur() && sense_is(6, 0x28));
    CHECK(tur() && mount());

    // eject keeps it away until a load; a reset is a new mount
    uint8_t ss[6] = {0x1B, 0, 0, 0, 2, 0};
    scsi(ss, 6, 0);
    CHECK(status == 0 && !tur() && sense_is(2, 0x3A));
    ss[4] = 3;
    scsi(ss, 6, 0);
    CHECK(!tur() && sense_is(6, 0x28) && tur());
    usbfs_reset();
    CHECK(tur() && mount());
    CHECK(!find("METER001.CSV"));

    // the meter log and a Save with its waveform record: a medium change, then METER001.CSV and WAVnnnn.CSV beside its shot
    CHECK(mlog_start(0, clock_ms));
    tick(10500);
    mlog_stop();
    struct mlog_view mv;
    mlog_view(&mv);
    CHECK(mv.rows >= 10U && mv.rows <= 11U);
    make_screen(5);
    CHECK(shots_request("W", clock_ms));
    struct wave_meta wm = {0, 0, 3, 8000, 1e6f, 4000.0f, {0.5f, 2.0f}, {-25, 40}, 1796333645U};
    shots_request_id(&wm.seq, &wm.ms);
    CHECK(waves_request(&wm));
    for (unsigned n = 0; (shots_busy() || waves_busy()) && n < 100000; n++) tick(1);
    idle();
    tick(USBFS_QUIET_MS + 10);
    tick(USBFS_GONE_MS);
    CHECK(!tur() && sense_is(6, 0x28) && tur() && mount());
    CHECK(mv.session == 1 && read_file("METER001.CSV", file, &size) && size == 30U + mv.rows * LOGCSV_METER_LINE);
    CHECK(!memcmp(file, "Time (s),Value,Unit,Function\r\n", 30));
    for (uint32_t i = 0; i < mv.rows; i++) {
        const char *ln = (const char *)file + 30 + i * 40;
        CHECK(!memcmp(ln + 18, ",+1.50000E+00,V,DC V\r\n", 22));
        CHECK(strtod(ln, NULL) == (double)i);  // a row a second from the first
    }
    char wname[16];
    snprintf(wname, sizeof wname, "WAV%04u.CSV", (unsigned)(wm.seq % 10000U));
    CHECK(read_file(wname, file, &size) && size == 26U + 8000U * 39U);
    CHECK(!memcmp(file, "Time (s),CH1 (V),CH2 (V)\r\n", 26));
    for (unsigned i = 0; i < 8000; i += 997) {
        char *ln = (char *)file + 26 + i * 39, *p;
        double t = strtod(ln, &p), v1 = strtod(p + 1, &p), v2 = strtod(p + 1, &p);
        CHECK(t > ((double)i - 4000.0) * 1e-6 - 1e-12 && t < ((double)i - 4000.0) * 1e-6 + 1e-12);
        CHECK(v1 == (count_of(1, i) + 25) * 0.5 / 25.0 && v2 == (count_of(2, i) - 40) * 2.0 / 25.0);
        CHECK(p[0] == '\r' && p[1] == '\n');
    }
    CHECK(find(wname)->date == clock_fat_date(1796333645U) && find(wname)->time == clock_fat_time(1796333645U));
    CHECK(find("METER001.CSV")->date == ((2026 - 1980) << 9 | 11 << 5 | 30));  // started while no time was set
    for (unsigned i = 1; i < ndir; i++) {  // right after its shot in the directory
        if (!strcmp(dir[i].name, wname)) CHECK(!strncmp(dir[i - 1].name, "SHOT", 4) && !strncmp(dir[i - 1].name + 4, wname + 3, 4));
    }
    // a second log: the first stays readable meanwhile; after the medium change both are listed, the meter logs before
    // the shots. Started with the clock set (an hour east of UTC): its start in the header and as its date
    CHECK(clock_set(1796333645U, 60, 1796333645U, clock_ms));
    CHECK(mlog_start(0, clock_ms));
    tick(50);
    CHECK(read_file("METER001.CSV", file, &size) && size == 30U + mv.rows * LOGCSV_METER_LINE);
    tick(3500);
    mlog_stop();
    tick(USBFS_QUIET_MS + 10);
    tick(USBFS_GONE_MS);
    CHECK(!tur() && sense_is(6, 0x28) && tur() && mount());
    CHECK(find("METER001.CSV") && read_file("METER002.CSV", file, &size) && size >= 55U + 3U * 40U && size <= 55U + 4U * 40U);
    CHECK(!memcmp(file, "Time (s) from 2026-12-03 22:34:05,Value,Unit,Function\r\n", 55) && file[55 + 18] == ',');
    CHECK(find("METER002.CSV")->date == clock_fat_date(1796333645U + 3600U));
    CHECK(find("INFO.TXT")->date == clock_fat_date(clock_local_now(clock_ms)));
    CHECK(!strcmp(dir[4].name, "METER001.CSV") && !strcmp(dir[5].name, "METER002.CSV") && !strncmp(dir[6].name, "SHOT", 4));

    // a decode log: DLOG001.BIN is the log as stored, sector by sector, listed after the shots and their CSVs
    CHECK(!find("DLOG001.BIN"));
    CHECK(dlog_start(8, 0, clock_ms));
    for (unsigned i = 0; i < 400U; i++) {
        uint8_t d[8] = {1, 3, 0, (uint8_t)i, 0, 2, 0, 0};
        CHECK(dlog_frame(1000ULL * i, 0, 8300, 9600, d, 8));
        tick(10);
    }
    dlog_stop();
    tick(USBFS_QUIET_MS + 10);
    tick(USBFS_GONE_MS);
    CHECK(!tur() && sense_is(6, 0x28) && tur() && mount());
    struct dlog_view dv[DLOG_VIEWS];
    CHECK(dlog_list(dv) == 1 && dv[0].sectors >= 1);
    CHECK(find("DLOG001.BIN") && !strcmp(dir[ndir - 1].name, "DLOG001.BIN"));
    CHECK(read_file("DLOG001.BIN", file, &size) && size == dv[0].sectors * 4096U);
    for (unsigned k = 0; k < dv[0].sectors; k++) {
        static uint8_t sec[4096];
        CHECK(dlog_read_sector(1, dv[0].first + k, sec) && memcmp(sec, file + k * 4096U, 4096) == 0);
    }
    CHECK(memcmp(file, "OSDL", 4) == 0);

    CHECK(fd.violations == 0);
    printf(fails ? "test_usb_files: %d failures\n" : "test_usb_files: all passed\n", fails);
    return fails ? 1 : 0;
}
