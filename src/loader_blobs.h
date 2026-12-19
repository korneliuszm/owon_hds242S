// The loader this image carries: linked for slot A, plus the patch that turns it into slot B's link (generated at
// build time by tools/mkslots.py; the format is in loader_update.h)
#ifndef LOADER_BLOBS_H
#define LOADER_BLOBS_H

#include <stdint.h>

extern const uint8_t loader_blob_a[], loader_blob_b_patch[];
extern const uint32_t loader_blob_a_len, loader_blob_b_patch_len;

#endif
