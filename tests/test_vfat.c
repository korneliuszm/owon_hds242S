// vfat.c: writes volume images of several file sets and a manifest of each, which test_vfat.py parses as a FAT16 volume
// (boot sector, both FATs, directory, every file's chain and content). Also checks the error path and the geometry.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "vfat.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

static unsigned bad_file = 99;
static unsigned reads;

// What file F holds at OFFSET: test_vfat.py computes the same
static uint8_t pattern(unsigned f, uint32_t off) { return (uint8_t)(f * 131U + off * 7U + (off >> 8) * 13U); }

static bool read_cb(void *ctx, unsigned file, uint32_t off, uint8_t *dst, uint32_t n) {
    (void)ctx;
    reads++;
    if (file == bad_file) return false;
    for (uint32_t i = 0; i < n; i++) dst[i] = pattern(file, off + i);
    return true;
}

static void write_image(const char *dir, const char *name, const struct vfat_snap *snap) {
    char path[512];
    uint8_t sec[VFAT_SECTOR];
    vfat_set(snap, read_cb, NULL, 0x12345678U);
    snprintf(path, sizeof path, "%s/%s.img", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        printf("FAIL cannot write %s\n", path);
        fails++;
        return;
    }
    static const uint8_t zero[VFAT_SECTOR];
    for (uint32_t lba = 0; lba < vfat_sectors(); lba++) {  // sparse: blank sectors are skipped (330 MB a volume)
        CHECK(vfat_read_sector(lba, sec));
        if (memcmp(sec, zero, sizeof sec)) {
            fseek(f, (long)lba * VFAT_SECTOR, SEEK_SET);
            fwrite(sec, 1, sizeof sec, f);
        }
    }
    fflush(f);
    CHECK(ftruncate(fileno(f), (off_t)vfat_sectors() * VFAT_SECTOR) == 0);
    fclose(f);
    snprintf(path, sizeof path, "%s/%s.txt", dir, name);
    f = fopen(path, "w");
    fprintf(f, "sectors %u\n", vfat_sectors());
    for (unsigned i = 0; i < VFAT_FILES; i++) {
        char nm[16] = {0};
        if (!vfat_present(snap, i)) continue;
        vfat_name(snap, i, nm);
        char base[9] = {0}, ext[4] = {0};
        for (int k = 0; k < 8; k++) base[k] = nm[k] == ' ' ? 0 : nm[k];
        memcpy(ext, nm + 8, 3);
        for (int k = 0; k < 3; k++) ext[k] = ext[k] == ' ' ? 0 : ext[k];
        snprintf(nm, sizeof nm, "%s.%s", base, ext);
        fprintf(f, "file %u %s %u %u\n", i, nm, vfat_size(snap, i), snap->when[i]);
    }
    fclose(f);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : ".";
    mkdir(dir, 0777);
    struct vfat_snap s;
    memset(&s, 0, sizeof s);
    CHECK(vfat_sectors() == 321U + 39885U * 16U);
    write_image(dir, "empty", &s);

    s.seq[0] = 1;
    s.size[VFAT_SHOT0] = 1;
    write_image(dir, "one", &s);

    // sizes around the sector and cluster edges, empty and the largest, a gap in the numbering
    static const uint32_t sizes[] = {0, 511, 512, 513, 1024, 2047, 4096, 40704, 40960, 99999};
    memset(&s, 0, sizeof s);
    for (unsigned i = 0; i < 10; i++) {
        s.seq[i] = 7 + i * 3;
        s.size[VFAT_SHOT0 + i] = sizes[i];
    }
    s.seq[10] = 10000 + 1234;  // a number past four digits: name from seq mod 10000
    s.size[VFAT_SHOT0 + 10] = 777;
    s.size[VFAT_WAV0 + 10] = 4097;  // a CSV beside it, and beside two others; one without its shot is not listed
    s.size[VFAT_WAV0 + 3] = VFAT_WAV_MAX + 5U;  // capped at its region
    s.size[VFAT_WAV0 + 1] = 312026;
    s.size[VFAT_WAV0 + 15] = 100;
    s.mseq[0] = 3;  // meter logs: a gap in the list, a number past three digits
    s.size[VFAT_METER0] = 30U + 40U * 1000U;
    s.mseq[1] = 1005;
    s.size[VFAT_METER0 + 1] = 70;
    s.mseq[4] = 9;
    s.size[VFAT_METER0 + 4] = 30U + 40U * 205U;
    s.size[VFAT_METER0 + 5] = 999;  // no session: not listed
    s.when[VFAT_INFO] = 1796333645U;  // dates: a fixed file, a log, a shot and its CSV (odd seconds: FAT keeps even ones)
    s.when[VFAT_METER0 + 4] = 1798761599U;
    s.when[VFAT_SHOT0 + 10] = s.when[VFAT_WAV0 + 10] = 1767225600U;
    write_image(dir, "mixed", &s);

    // all twenty, then one dropped at the front and one added at the back
    memset(&s, 0, sizeof s);
    for (unsigned i = 0; i < VFAT_SHOTS; i++) {
        s.seq[i] = 100 + i;
        s.size[VFAT_SHOT0 + i] = 40704U - i * 1999U;
        s.size[VFAT_WAV0 + i] = 312026U - i * 4099U;
    }
    for (unsigned i = 0; i < VFAT_LOGS; i++) {
        s.mseq[i] = 50 + i;
        s.size[VFAT_METER0 + i] = 30U + 40U * (1U + i * 977U);
    }
    s.size[VFAT_METER0] = s.size[VFAT_METER0 + VFAT_LOGS - 1U] = 30U + 40U * 399160U;  // the longest log
    write_image(dir, "full", &s);
    memmove(s.seq, s.seq + 1, (VFAT_SHOTS - 1) * sizeof s.seq[0]);
    memmove(s.size + VFAT_SHOT0, s.size + VFAT_SHOT0 + 1, (VFAT_SHOTS - 1) * sizeof s.size[0]);
    memmove(s.size + VFAT_WAV0, s.size + VFAT_WAV0 + 1, (VFAT_SHOTS - 1) * sizeof s.size[0]);
    s.seq[VFAT_SHOTS - 1] = 120;
    s.size[VFAT_WAV0 - 1] = 12345;
    s.size[VFAT_FILES - 1] = 0;  // the newest without a CSV
    write_image(dir, "rolled", &s);

    // out of range, and the data callback's failure comes back as false
    uint8_t sec[VFAT_SECTOR];
    CHECK(!vfat_read_sector(vfat_sectors(), sec));
    bad_file = VFAT_CAL;
    vfat_set(&s, read_cb, NULL, 1);
    unsigned failed = 0;
    for (uint32_t lba = 0; lba < vfat_sectors(); lba++) failed += !vfat_read_sector(lba, sec);
    CHECK(failed > 0);
    bad_file = 99;
    // a free sector in a shot region with no shot reads as zeros and never calls the data callback
    memset(&s, 0, sizeof s);
    vfat_set(&s, read_cb, NULL, 1);
    reads = 0;
    CHECK(vfat_read_sector(321U + (39007U - 2U) * 16U + 5U, sec) && sec[0] == 0 && sec[511] == 0 && reads == 0);  // shot 1
    CHECK(vfat_read_sector(321U + (7U - 2U) * 16U, sec) && reads == 0);  // no meter log
    // the last sector of the volume: the last CSV's region
    CHECK(vfat_read_sector(vfat_sectors() - 1U, sec) && reads == 0);

    printf(fails ? "test_vfat: %d failures\n" : "test_vfat: all passed\n", fails);
    return fails ? 1 : 0;
}
