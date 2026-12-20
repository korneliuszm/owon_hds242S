// Layout of the SPI0 data flash (8 MB, 4 KB sectors: GigaDevice GD25Q64E, or a Macronix of that size; docs/internals.md "Settings storage").
// Stock's FAT volume nominally spans the chip but holds 8 KB below 0x48000; its free clusters up to 0x16EFFF still hold
// old bytes. Below 0x100000 is never touched (AGENTS.md); the logs fill 0x200000-0x6FFFFF, in clusters stock's FAT
// marks free and that were blank. Our raw region is the last 1 MB: superblock, settings ring, one test sector, the
// screenshot slots and the reference waveforms; its last 80 KB stay erased.
#ifndef DFLASH_LAYOUT_H
#define DFLASH_LAYOUT_H

#define DF_SECTOR 0x1000U
#define DF_PAGE 0x100U
#define DF_SIZE 0x800000U
#define DF_RAW_BASE 0x700000U     // start of our region
#define DF_RAW_SIZE 0x100000U
#define DF_SUPER_BASE DF_RAW_BASE  // superblock: one sector, written once
#define DF_RING_BASE 0x701000U     // settings ring: 16 sectors
#define DF_RING_UNITS 16U
#define DF_RING_END (DF_RING_BASE + DF_RING_UNITS * DF_SECTOR)  // 0x711000; the rest of the raw region is reserved
#define DF_TEST_BASE DF_RING_END   // one spare sector for :DEBug:DFLASH:ETEST (erase, program, read back, erase)
#define DF_TEST_END (DF_TEST_BASE + DF_SECTOR)

// Screenshot slots (src/shots.c): 21 of 10 sectors, the 21st always the one being recycled, so 20 stay readable
#define DF_SHOT_BASE DF_TEST_END
#define DF_SHOT_SLOT_SECTORS 10U
#define DF_SHOT_SLOT_BYTES (DF_SHOT_SLOT_SECTORS * DF_SECTOR)
#define DF_SHOT_SLOTS 21U
#define DF_SHOT_END (DF_SHOT_BASE + DF_SHOT_SLOTS * DF_SHOT_SLOT_BYTES)  // 0x7E4000

// Reference waveforms (src/refs.c): 4, each in two sectors used in turn; 0x7EC000-0x7FFFFF stays reserved
#define DF_REF_BASE DF_SHOT_END
#define DF_REF_SLOTS 4U
#define DF_REF_END (DF_REF_BASE + 2U * DF_REF_SLOTS * DF_SECTOR)  // 0x7EC000

// The decode logs (src/dlog.c): frames of a serial decoder (Modbus RTU first) kept for later analysis, a ring of sectors in
// the blank part of the clusters stock's FAT marks free (from 0x170000: the old bytes below 0x16F000 are left alone, as
// for the meter logs). 0x100000-0x16FFFF and the rest of 0x100000-0x1FFFFF stay free (gateware.md's staging plan).
#define DF_DLOG_BASE 0x170000U
#define DF_DLOG_SECTORS 144U
#define DF_DLOG_END (DF_DLOG_BASE + DF_DLOG_SECTORS * DF_SECTOR)  // 0x200000: the meter logs follow

// The meter logs (src/mlog.c): a ring of sectors shared by up to 20 logs, each sector tagged first
#define DF_MLOG_BASE 0x200000U
#define DF_MLOG_SECTORS 1175U
#define DF_MLOG_END (DF_MLOG_BASE + DF_MLOG_SECTORS * DF_SECTOR)  // 0x697000

// Waveform records saved with the screenshots (src/waves.c): 21 slots of 5 sectors, the 21st the one recycled
#define DF_WAVE_BASE 0x697000U
#define DF_WAVE_SLOT_SECTORS 5U
#define DF_WAVE_SLOT_BYTES (DF_WAVE_SLOT_SECTORS * DF_SECTOR)
#define DF_WAVE_SLOTS 21U
#define DF_WAVE_END (DF_WAVE_BASE + DF_WAVE_SLOTS * DF_WAVE_SLOT_BYTES)  // 0x700000: our raw region follows

// The gate for every use: SPI NOR of 8 MB that takes the same read, program and 4 KB erase commands
#define DF_JEDEC_GD 0xC84017U      // GigaDevice, on the owner's unit
#define DF_JEDEC_MX 0xC22017U      // Macronix: the ID stock's driver names (08031118), on some units; not tried yet

#define DF_SUPER_MAGIC 0x4644534FU  // "OSDF"
#define DF_SUPER_VERSION 1U
#define DF_FAT_STOCK 0U             // fat_state: 0 stock's volume, left as it is; 1 blank, 2 formatted (later)

#endif
