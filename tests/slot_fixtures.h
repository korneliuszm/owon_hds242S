// Loader and main images for the slot tests: plausible vectors, the loader tag, pseudo-random bodies.
#ifndef SLOT_FIXTURES_H
#define SLOT_FIXTURES_H

#include <stdio.h>
#include <string.h>

#include "boardmap.h"
#include "crc32.h"
#include "slots.h"
#include "stage0/stage0_board.h"

static int fails;
#define CHECK(c)                                                \
    do {                                                        \
        if (!(c)) {                                             \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            fails++;                                            \
        }                                                       \
    } while (0)

#define FLASH_BYTES (FLASH_END - OURS_BASE)  // up to the commit page, as slots.c reads it: MEM on either board

static inline void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static inline uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static uint32_t rng_state = 12345;
static inline uint32_t rnd(void) {
    rng_state = rng_state * 1664525U + 1013904223U;
    return rng_state >> 8;
}

// A loader image of LEN bytes linked for SLOT with VERSION in its tag
static inline void make_loader(uint8_t *img, uint32_t len, int slot, uint32_t version) {
    for (uint32_t i = 0; i < len; i++) img[i] = (uint8_t)rnd();
    put32(img, MAILBOX_ADDR);
    put32(img + 4, SLOT_BASE(slot) + 0x41U);  // Thumb entry inside the image, even the smallest
    put32(img + LOADER_TAG_OFF, LOADER_TAG_MAGIC);
    put32(img + LOADER_TAG_OFF + 4, version);
}

// The stage 0 page's version tag (layout.h struct stage0_tag): the main image writes slots only under its board's
static inline void put_stage0_tag(uint8_t *mem, uint32_t stage0_base, uint32_t version) {
    uint8_t *t = mem + (stage0_base - OURS_BASE) + STAGE0_TAG_OFF;
    put32(t, STAGE0_TAG_MAGIC);
    put32(t + 4, version);
}

// The image and its header as the slot writer leaves them
static inline void put_slot(uint8_t *mem, int slot, const uint8_t *img, uint32_t len, uint32_t version) {
    uint8_t *base = mem + (SLOT_BASE(slot) - OURS_BASE);
    memset(base, 0xFF, SLOT_SIZE);
    memcpy(base, img, len);
    struct slot_header h;
    slots_make_header(&h, version, len, crc32(0, img, len));
    memcpy(base + SLOT_HEADER_OFF, &h, sizeof h);
}

// The main image where the board stage 0 is built for has it (stage0_board.h), with its commit record
static inline void put_app(uint8_t *mem, uint32_t len) {
    uint8_t *app = mem + (APP_BASE - OURS_BASE);
    for (uint32_t i = 0; i < len; i++) app[i] = (uint8_t)rnd();
    put32(app, MAILBOX_ADDR);
    put32(app + 4, APP_BASE + 0x101U);
    uint32_t crc = crc32(0, app, len);
    uint8_t *c = mem + (COMMIT_PAGE - OURS_BASE);
    put32(c, COMMIT_MAGIC);
    put32(c + 4, len);
    put32(c + 8, crc);
    put32(c + 12, ~(COMMIT_MAGIC ^ len ^ crc));
}

#endif
