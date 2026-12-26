// app.bin's lead page and the image's own tag (layout.h, ld/app.ld.in). On the 512 KB boards the loader starts the lead
// page as an image's vector table; its reset handler sets VTOR to the real one, a page further on.
#include <stddef.h>
#include <stdint.h>

#include "layout.h"

extern uint32_t _estack;
extern void reset_handler(void);

struct lead {
    const void *sp;
    void (*reset)(void);
    uint32_t spare[LEAD_TAG_OFF / 4U - 2U];
    struct lead_tag tag;
};
_Static_assert(offsetof(struct lead, tag) == LEAD_TAG_OFF && sizeof(struct lead) <= STAGE0_TAG_OFF, "the tag's place");

__attribute__((section(".lead"), used)) static const struct lead lead = {
    &_estack, reset_handler, {0xFFFFFFFFU, 0xFFFFFFFFU}, {LEAD_TAG_MAGIC, LEAD_VERSION, APP_LINK_BASE}};

__attribute__((section(".app_tag"), used)) static const struct app_tag app_tag = {APP_TAG_MAGIC, APP_LINK_BASE};
