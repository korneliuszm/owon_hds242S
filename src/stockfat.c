#include "stockfat.h"

#include <stdbool.h>
#include <string.h>

#include "dataflash.h"

#define SECTOR 4096U  // the partition table counts in these (stock's diskio: one erase sector)
#define HEAD 64U      // of a boot sector: all that a FAT12 or FAT16 one has before its code

struct vol {
    uint32_t fat, data, cluster, n;  // addresses of the first FAT and of cluster 2, bytes a cluster, how many
    bool fat16;
};

static uint32_t rd16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return rd16(p) | rd16(p + 2) << 16; }

static bool signed_sector(uint32_t addr) {
    uint8_t b[2];
    df_read(addr + 510U, b, 2);
    return b[0] == 0x55U && b[1] == 0xAAU;
}

static bool volume_at(uint32_t base, struct vol *v) {
    uint8_t b[HEAD];
    if (base > DF_SIZE - SECTOR || !signed_sector(base)) return false;
    df_read(base, b, sizeof b);
    uint32_t bps = rd16(b + 11), spc = b[13], reserved = rd16(b + 14), fats = b[16], root = rd16(b + 17);
    uint32_t total = rd16(b + 19) ? rd16(b + 19) : rd32(b + 32), fat_len = rd16(b + 22);
    if (memcmp(b + 54, "FAT", 3) != 0 || (bps != 512U && bps != 1024U && bps != 2048U && bps != 4096U)) return false;
    if (!spc || (spc & (spc - 1U)) || !reserved || fats < 1U || fats > 2U || !root || !fat_len) return false;
    uint32_t meta = reserved + fats * fat_len + (root * 32U + bps - 1U) / bps;
    if (total > (DF_SIZE - base) / bps || meta >= total) return false;
    v->fat = base + reserved * bps;
    v->data = base + meta * bps;
    v->cluster = spc * bps;
    v->n = (total - meta) / spc;
    v->fat16 = v->n >= 4085U;
    return v->n > 0U && (v->n + 2U) * (v->fat16 ? 4U : 3U) <= fat_len * bps * 2U;  // the FAT has all of them
}

// As FatFs looks: a boot sector at the start, or else where the first partition begins
static bool volume(struct vol *v) {
    uint8_t e[16];
    if (volume_at(0, v)) return true;
    if (!signed_sector(0)) return false;
    df_read(446U, e, sizeof e);
    uint32_t lba = rd32(e + 8);
    return e[4] != 0U && lba > 0U && lba < DF_SIZE / SECTOR && volume_at(lba * SECTOR, v);
}

static uint32_t entry(const struct vol *v, uint32_t c) {
    uint8_t b[2];
    df_read(v->fat + (v->fat16 ? 2U * c : c + c / 2U), b, 2);
    uint32_t e = rd16(b);
    return v->fat16 ? e : c & 1U ? e >> 4 : e & 0xFFFU;
}

enum stockfat stockfat_range(uint32_t from, uint32_t to) {
    struct vol v;
    if (!volume(&v) || v.data > from) return SF_UNREADABLE;
    for (uint32_t c = (from - v.data) / v.cluster; c < v.n && v.data + c * v.cluster < to; c++) {
        if (entry(&v, c + 2U) != 0U) return SF_USED;
    }
    return SF_FREE;
}
