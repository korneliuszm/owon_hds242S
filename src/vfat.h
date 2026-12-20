// A read-only FAT16 volume made sector by sector: boot sector, both FATs and the root directory are computed from a
// small snapshot of file sizes, file data comes from a callback. No FAT library, nothing is stored or written.
// Hardware-free (tests/test_vfat.c + test_vfat.py read the image back). docs/internals.md "Composite USB".
//
// Fixed geometry, so a changing file list never moves a cluster: 8 KB clusters, files at fixed clusters (INFO, SETTINGS,
// LOG, CAL, then 20 regions for the meter logs, 20 for the shots, 20 for their waveform CSVs and 9 for the decode logs); the chain of a file is
// as long as its size. FAT16: the cluster count keeps between FAT12's 4084 and FAT32's 65525. The volume is about
// 330 MB, nearly all of it the meter logs' regions (each as large as the longest log); nothing is stored for it.
#ifndef VFAT_H
#define VFAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VFAT_SECTOR 512U
#define VFAT_SPC 16U  // sectors a cluster
#define VFAT_CLUSTER (VFAT_SPC * VFAT_SECTOR)
#define VFAT_SHOTS 20U  // shots.h SHOT_KEEP
#define VFAT_LOGS 20U   // mlog.h MLOG_LOGS
#define VFAT_SHOT_CLUSTERS 5U    // 40,960 bytes: a slot's room for the PNG (shots.h) is 40,704
#define VFAT_WAV_CLUSTERS 39U    // 319,488 bytes: a WAVnnnn.CSV of 8000 lines (logcsv.h) is at most 312,026
#define VFAT_METER_CLUSTERS 1950U  // 15,974,400 bytes: a METERnnn.CSV of 399,160 lines (mlog.h) is at most 15,966,430
#define VFAT_DLOGS 9U   // dlog.h DLOG_VIEWS: the stored logs and a running one
#define VFAT_DLOG_CLUSTERS 72U     // 589,824 bytes: a DLOGnnn.BIN of 143 sectors (dlog.h DLOG_SECTORS_MAX) is 585,728
#define VFAT_SHOT_MAX (VFAT_SHOT_CLUSTERS * VFAT_CLUSTER)
#define VFAT_WAV_MAX (VFAT_WAV_CLUSTERS * VFAT_CLUSTER)
#define VFAT_DLOG_MAX (VFAT_DLOG_CLUSTERS * VFAT_CLUSTER)
#define VFAT_METER_MAX (VFAT_METER_CLUSTERS * VFAT_CLUSTER)

enum {
    VFAT_INFO, VFAT_SETTINGS, VFAT_LOG, VFAT_CAL, VFAT_METER0,
    VFAT_SHOT0 = VFAT_METER0 + VFAT_LOGS, VFAT_WAV0 = VFAT_SHOT0 + VFAT_SHOTS,
    VFAT_DLOG0 = VFAT_WAV0 + VFAT_SHOTS, VFAT_FILES = VFAT_DLOG0 + VFAT_DLOGS
};

#define VFAT_INFO_SIZE 1024U
#define VFAT_SETTINGS_SIZE 2048U  // about 1,040 bytes of text (settings_text), with room for more keys
#define VFAT_LOG_SIZE 2048U
#define VFAT_CAL_SIZE 12288U  // CALBIN_BASE-FLASH_TOP (layout.h)

// The files of one mount. The four fixed ones always exist; meter log i when mseq[i] is not 0 and it has a size
// (METER<mseq mod 1000>.CSV); shot i when seq[i] is not 0 (SHOT<seq mod 10000>.PNG, maybe empty), and its
// WAV<seq mod 10000>.CSV when that also has a size.
struct vfat_snap {
    uint32_t size[VFAT_FILES];
    uint32_t when[VFAT_FILES];  // each file's date, local seconds (clock.h); 0: the fixed 2026-11-30
    uint32_t seq[VFAT_SHOTS];
    uint32_t mseq[VFAT_LOGS];
    uint32_t dseq[VFAT_DLOGS];  // decode logs: DLOG<dseq mod 1000>.BIN, the log as stored (sectors of 4 KB, dlog.h)
};

// Reads N bytes of file FILE from OFFSET (offset + n <= its size); false: unreadable (a medium error to the host)
typedef bool (*vfat_read_fn)(void *ctx, unsigned file, uint32_t offset, uint8_t *dst, uint32_t n);

void vfat_set(const struct vfat_snap *snap, vfat_read_fn read, void *ctx, uint32_t volume_id);
uint32_t vfat_sectors(void);                          // the volume's size
bool vfat_read_sector(uint32_t lba, uint8_t *out);    // 512 bytes; false: outside, or the data callback failed
bool vfat_present(const struct vfat_snap *snap, unsigned file);
uint32_t vfat_size(const struct vfat_snap *snap, unsigned file);  // as the directory gives it (capped at its region)
void vfat_name(const struct vfat_snap *snap, unsigned file, char name[11]);  // 8.3, blank padded

#endif
