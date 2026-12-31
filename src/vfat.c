#include "vfat.h"

#include <string.h>

#include "clock.h"

// Layout: sector 0 boot, FAT 1 and 2 (159 sectors each), the root directory (8 sectors, 128 entries), then the clusters
#define FAT_SECTORS 159U
#define FAT1_LBA 1U
#define FAT2_LBA (FAT1_LBA + FAT_SECTORS)
#define ROOT_LBA (FAT2_LBA + FAT_SECTORS)
#define ROOT_SECTORS 8U
#define DATA_LBA (ROOT_LBA + ROOT_SECTORS)
#define METER_BASE 7U  // INFO 2, SETTINGS 3, LOG 4, CAL 5-6
#define SHOT_BASE (METER_BASE + VFAT_LOGS * VFAT_METER_CLUSTERS)
#define WAV_BASE (SHOT_BASE + VFAT_SHOTS * VFAT_SHOT_CLUSTERS)
#define DLOG_BASE (WAV_BASE + VFAT_SHOTS * VFAT_WAV_CLUSTERS)
#define LAST_CLUSTER (DLOG_BASE + VFAT_DLOGS * VFAT_DLOG_CLUSTERS - 1U)
#define DATA_CLUSTERS (LAST_CLUSTER - 1U)
#define TOTAL_SECTORS (DATA_LBA + DATA_CLUSTERS * VFAT_SPC)
#define FAT_DATE ((2026U - 1980U) << 9 | 11U << 5 | 30U)  // 2026-11-30: a file from while no time was set

_Static_assert(FAT_SECTORS * VFAT_SECTOR >= (LAST_CLUSTER + 1U) * 2U, "the FAT holds every cluster");
_Static_assert(DATA_CLUSTERS >= 4085U + 64U && DATA_CLUSTERS < 65525U, "a FAT16 volume, with a margin from FAT12");
_Static_assert(FAT_SECTORS * VFAT_SECTOR < (LAST_CLUSTER + 1U) * 2U + VFAT_SECTOR, "no spare FAT sector");
_Static_assert(TOTAL_SECTORS >= 65536U, "the sector count goes in the boot sector's 32-bit field");
_Static_assert(VFAT_INFO_SIZE <= VFAT_CLUSTER && VFAT_SETTINGS_SIZE <= VFAT_CLUSTER && VFAT_LOG_SIZE <= VFAT_CLUSTER &&
                   VFAT_CAL_SIZE <= 2U * VFAT_CLUSTER,
               "fixed files fit their clusters");
_Static_assert(ROOT_SECTORS * 16U >= 1U + VFAT_FILES, "the root directory holds every entry");

static const uint32_t small_base[5] = {2, 3, 4, 5, METER_BASE};
static const uint32_t small_size[4] = {VFAT_INFO_SIZE, VFAT_SETTINGS_SIZE, VFAT_LOG_SIZE, VFAT_CAL_SIZE};

static struct {
    const struct vfat_snap *snap;  // kept by pointer: the caller owns it and does not change it while mounted
    vfat_read_fn read;
    void *ctx;
    uint32_t id;
} V;

void vfat_set(const struct vfat_snap *snap, vfat_read_fn read, void *ctx, uint32_t volume_id) {
    V.snap = snap;
    if (read) {
        V.read = read;
        V.ctx = ctx;
    }
    V.id = volume_id;
}

uint32_t vfat_sectors(void) { return TOTAL_SECTORS; }

static uint32_t first_cluster(unsigned f) {
    if (f < VFAT_METER0) return small_base[f];
    if (f < VFAT_SHOT0) return METER_BASE + (f - VFAT_METER0) * VFAT_METER_CLUSTERS;
    if (f < VFAT_WAV0) return SHOT_BASE + (f - VFAT_SHOT0) * VFAT_SHOT_CLUSTERS;
    if (f >= VFAT_DLOG0) return DLOG_BASE + (f - VFAT_DLOG0) * VFAT_DLOG_CLUSTERS;
    return WAV_BASE + (f - VFAT_WAV0) * VFAT_WAV_CLUSTERS;
}

bool vfat_present(const struct vfat_snap *snap, unsigned f) {
    if (f < VFAT_METER0) return true;
    if (f < VFAT_SHOT0) return snap->mseq[f - VFAT_METER0] != 0 && snap->size[f] != 0;
    if (f < VFAT_WAV0) return snap->seq[f - VFAT_SHOT0] != 0;
    if (f >= VFAT_DLOG0) return f < VFAT_FILES && snap->dseq[f - VFAT_DLOG0] != 0 && snap->size[f] != 0;
    return snap->seq[f - VFAT_WAV0] != 0 && snap->size[f] != 0;
}

uint32_t vfat_size(const struct vfat_snap *snap, unsigned f) {
    if (f < VFAT_METER0) return small_size[f];
    if (!vfat_present(snap, f)) return 0;
    uint32_t n = snap->size[f], max = f < VFAT_SHOT0 ? VFAT_METER_MAX : f < VFAT_WAV0 ? VFAT_SHOT_MAX : f < VFAT_DLOG0 ? VFAT_WAV_MAX : VFAT_DLOG_MAX;
    return n > max ? max : n;
}

static uint32_t clusters_of(unsigned f) { return (vfat_size(V.snap, f) + VFAT_CLUSTER - 1U) / VFAT_CLUSTER; }

// The file a data cluster belongs to, and its index within the file; false for a free cluster
static bool owner_of(uint32_t c, unsigned *f, uint32_t *idx) {
    unsigned g;
    if (c < 2U || c > LAST_CLUSTER) return false;
    if (c < METER_BASE) {
        for (g = 0; g + 1U < VFAT_METER0 && c >= small_base[g + 1]; g++) {
        }
    } else if (c < SHOT_BASE) {
        g = VFAT_METER0 + (c - METER_BASE) / VFAT_METER_CLUSTERS;
    } else if (c < WAV_BASE) {
        g = VFAT_SHOT0 + (c - SHOT_BASE) / VFAT_SHOT_CLUSTERS;
    } else if (c < DLOG_BASE) {
        g = VFAT_WAV0 + (c - WAV_BASE) / VFAT_WAV_CLUSTERS;
    } else {
        g = VFAT_DLOG0 + (c - DLOG_BASE) / VFAT_DLOG_CLUSTERS;
    }
    uint32_t i = c - first_cluster(g);
    if (i >= clusters_of(g)) return false;
    *f = g;
    *idx = i;
    return true;
}

static uint32_t fat_entry(uint32_t c) {
    unsigned f;
    uint32_t i;
    if (c == 0) return 0xFFF8U;  // media descriptor
    if (c == 1) return 0xFFFFU;
    if (!owner_of(c, &f, &i)) return 0;
    return i + 1U == clusters_of(f) ? 0xFFFFU : c + 1U;
}

static void fat_sector(uint32_t n, uint8_t *out) {
    for (uint32_t k = 0; k < VFAT_SECTOR; k += 2) {
        uint32_t e = fat_entry((n * VFAT_SECTOR + k) / 2U);
        out[k] = (uint8_t)e;
        out[k + 1] = (uint8_t)(e >> 8);
    }
}

static void wr16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void wr32(uint8_t *p, uint32_t v) {
    wr16(p, v);
    wr16(p + 2, v >> 16);
}

void vfat_name(const struct vfat_snap *snap, unsigned file, char name[11]) {
    static const char fixed[4][12] = {"INFO    TXT", "SETTINGSTXT", "LOG     TXT", "CAL     BIN"};
    if (file < VFAT_METER0) {
        memcpy(name, fixed[file], 11);
        return;
    }
    if (file < VFAT_SHOT0) {
        uint32_t n = snap->mseq[file - VFAT_METER0] % 1000U;
        memcpy(name, "METER000CSV", 11);
        for (int i = 7; i >= 5; i--, n /= 10U) name[i] = (char)('0' + n % 10U);
        return;
    }
    if (file >= VFAT_DLOG0) {
        uint32_t d = snap->dseq[file - VFAT_DLOG0] % 1000U;
        memcpy(name, "DLOG000 BIN", 11);
        for (int i = 6; i >= 4; i--, d /= 10U) name[i] = (char)('0' + d % 10U);
        return;
    }
    bool shot = file < VFAT_WAV0;
    uint32_t n = snap->seq[file - (shot ? VFAT_SHOT0 : VFAT_WAV0)] % 10000U;
    memcpy(name, shot ? "SHOT0000PNG" : "WAV0000 CSV", 11);
    for (int i = shot ? 7 : 6, k = 0; k < 4; i--, k++) {
        name[i] = (char)('0' + n % 10U);
        n /= 10U;
    }
}

static void dir_entry(uint8_t *e, const char name[11], unsigned attr, uint32_t cluster, uint32_t size, uint32_t when) {
    uint16_t date = when ? clock_fat_date(when) : FAT_DATE, time = when ? clock_fat_time(when) : 0U;
    memset(e, 0, 32);
    memcpy(e, name, 11);
    e[11] = (uint8_t)attr;
    wr16(e + 14, time);  // created, accessed and written: one time
    wr16(e + 16, date);
    wr16(e + 18, date);
    wr16(e + 22, time);
    wr16(e + 24, date);
    wr16(e + 26, cluster);
    wr32(e + 28, size);
}

// The directory's order: the fixed files, the meter logs, each shot followed by its CSV (oldest first), then the decode logs
static unsigned dir_file(unsigned k) {
    if (k < VFAT_SHOT0) return k;
    if (k >= VFAT_SHOT0 + 2U * VFAT_SHOTS) return VFAT_DLOG0 + (k - VFAT_SHOT0 - 2U * VFAT_SHOTS);
    k -= VFAT_SHOT0;
    return (k % 2U ? VFAT_WAV0 : VFAT_SHOT0) + k / 2U;
}

static void root_sector(uint32_t n, uint8_t *out) {
    memset(out, 0, VFAT_SECTOR);
    // entry 0 the volume label, then the files that exist
    unsigned e = 0, base = n * 16U;
    for (unsigned k = 0; k <= VFAT_FILES; k++) {
        unsigned file = k == 0 ? 0 : dir_file(k - 1U);
        if (k > 0 && !vfat_present(V.snap, file)) continue;
        if (e >= base && e < base + 16U) {
            uint8_t *p = out + (e - base) * 32U;
            if (k == 0) {
                dir_entry(p, "FREEHDS    ", 0x08, 0, 0, 0);
            } else {
                char name[11];
                uint32_t size = vfat_size(V.snap, file);
                vfat_name(V.snap, file, name);
                dir_entry(p, name, 0x01, size ? first_cluster(file) : 0, size, V.snap->when[file]);
            }
        }
        e++;
    }
}

static void boot_sector(uint8_t *b) {
    memset(b, 0, VFAT_SECTOR);
    b[0] = 0xEB;
    b[1] = 0x3C;
    b[2] = 0x90;
    memcpy(b + 3, "OSCOPE  ", 8);
    wr16(b + 11, VFAT_SECTOR);
    b[13] = VFAT_SPC;
    wr16(b + 14, 1);            // reserved: this sector
    b[16] = 2;                  // FATs
    wr16(b + 17, ROOT_SECTORS * 16U);
    wr16(b + 19, 0);  // the count is in the 32-bit field
    wr32(b + 32, TOTAL_SECTORS);
    b[21] = 0xF8;
    wr16(b + 22, FAT_SECTORS);
    wr16(b + 24, 32);           // geometry for old BIOSes only
    wr16(b + 26, 2);
    b[36] = 0x80;
    b[38] = 0x29;
    wr32(b + 39, V.id);
    memcpy(b + 43, "FREEHDS    ", 11);
    memcpy(b + 54, "FAT16   ", 8);
    b[510] = 0x55;
    b[511] = 0xAA;
}

bool vfat_read_sector(uint32_t lba, uint8_t *out) {
    if (lba >= TOTAL_SECTORS) return false;
    if (lba == 0) {
        boot_sector(out);
    } else if (lba < ROOT_LBA) {
        fat_sector((lba - FAT1_LBA) % FAT_SECTORS, out);
    } else if (lba < DATA_LBA) {
        root_sector(lba - ROOT_LBA, out);
    } else {
        unsigned f;
        uint32_t i;
        memset(out, 0, VFAT_SECTOR);
        if (!owner_of(2U + (lba - DATA_LBA) / VFAT_SPC, &f, &i)) return true;
        uint32_t off = i * VFAT_CLUSTER + (lba - DATA_LBA) % VFAT_SPC * VFAT_SECTOR, size = vfat_size(V.snap, f);
        if (off >= size) return true;  // the last cluster's slack
        uint32_t n = size - off;
        if (n > VFAT_SECTOR) n = VFAT_SECTOR;
        return V.read(V.ctx, f, off, out, n);
    }
    return true;
}
