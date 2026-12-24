// Reads stock's FAT volume in the data flash (never writes it): are the clusters of a range free? The FPGA image's first
// erase asks this (gwstore.c). Hardware-free over dataflash.h's df_read.
#ifndef STOCKFAT_H
#define STOCKFAT_H

#include <stdint.h>

enum stockfat {
    SF_FREE,        // every cluster touching the range is marked free, or lies outside the volume
    SF_USED,        // at least one is not free (a file, a bad or a reserved one)
    SF_UNREADABLE,  // no FAT12 or FAT16 volume found that fits the chip and starts its data below the range
};

enum stockfat stockfat_range(uint32_t from, uint32_t to);  // data flash addresses, TO not included; a few ms at most

#endif
