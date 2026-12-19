#include "slots.h"

#include "crc32.h"

static uint32_t rd32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

bool slots_vectors_ok(const uint8_t *img, uint32_t base, uint32_t length) {
    uint32_t sp = rd32(img), reset = rd32(img + 4);
    return sp > RAM_BASE && sp <= MAILBOX_ADDR && sp % 8U == 0 && (reset & 1U) && reset - 1U >= base &&
           reset - 1U < base + length;
}

bool slots_image_ok(const uint8_t *img, uint32_t length, int slot, uint32_t *version) {
    if (length < LOADER_TAG_OFF + sizeof(struct loader_tag) || length > SLOT_IMAGE_MAX) return false;
    if (!slots_vectors_ok(img, SLOT_BASE(slot), length)) return false;
    if (rd32(img + LOADER_TAG_OFF) != LOADER_TAG_MAGIC) return false;
    *version = rd32(img + LOADER_TAG_OFF + 4);
    return *version != 0;
}

void slots_make_header(struct slot_header *h, uint32_t version, uint32_t length, uint32_t crc) {
    h->magic = SLOT_MAGIC;
    h->version = version;
    h->length = length;
    h->crc = crc;
    h->check = ~(SLOT_MAGIC ^ version ^ length ^ crc);
}

static void scan_slot(const uint8_t *mem, int i, struct slot_info *s) {
    const uint8_t *img = mem + (SLOT_BASE(i) - STAGE0_BASE), *h = img + SLOT_HEADER_OFF;
    uint32_t magic = rd32(h), version = rd32(h + 4), length = rd32(h + 8), crc = rd32(h + 12), tag_version;
    s->valid = false;
    if (magic != SLOT_MAGIC || rd32(h + 16) != ~(magic ^ version ^ length ^ crc)) return;
    if (!slots_image_ok(img, length, i, &tag_version) || tag_version != version) return;
    if (crc32(0, img, length) != crc) return;
    s->valid = true;
    s->version = version;
    s->length = length;
    s->crc = crc;
}

void slots_scan(const uint8_t *mem, struct slots *out) {
    scan_slot(mem, 0, &out->slot[0]);
    scan_slot(mem, 1, &out->slot[1]);
    bool a = out->slot[0].valid, b = out->slot[1].valid;
    out->active = a && b ? (out->slot[1].version > out->slot[0].version ? 1 : 0) : a ? 0 : b ? 1 : -1;
}

bool slots_app_ok(const uint8_t *mem, void (*feed)(void)) {
    const uint8_t *app = mem + (APP_BASE - STAGE0_BASE), *c = mem + (COMMIT_PAGE - STAGE0_BASE);
    uint32_t magic = rd32(c), length = rd32(c + 4), crc = rd32(c + 8);
    if (magic != COMMIT_MAGIC || rd32(c + 12) != ~(magic ^ length ^ crc)) return false;
    if (length < 8U || length > APP_MAX || !slots_vectors_ok(app, APP_BASE, length)) return false;
    uint32_t sum = 0;
    for (uint32_t off = 0; off < length; off += 0x4000U) {
        if (feed) feed();
        sum = crc32(sum, app + off, length - off < 0x4000U ? length - off : 0x4000U);
    }
    return sum == crc;
}

uint32_t slots_stage0_version(const uint8_t *mem) {
    const uint8_t *t = mem + STAGE0_TAG_OFF;
    return rd32(t) == STAGE0_TAG_MAGIC ? rd32(t + 4) : 1U;
}

int slots_pick(const struct slots *s, bool other) {
    if (s->active >= 0 && other && s->slot[1 - s->active].valid) return 1 - s->active;
    return s->active;
}

enum boot_target slots_boot_target(const uint8_t *mem, bool rollback, void (*feed)(void)) {
    struct slots s;
    slots_scan(mem, &s);
    int pick = slots_pick(&s, rollback);
    if (pick >= 0) return pick ? BOOT_SLOT_B : BOOT_SLOT_A;
    return slots_app_ok(mem, feed) ? BOOT_APP : BOOT_NONE;
}
