// The loader's screen (src/loader/loader.c): why it stayed and how to leave it, and the update's progress in the
// toolkit's progress box. Hardware-free: drawn into the frame given to gfx_init().
#ifndef UI_LOADER_SCREEN_H
#define UI_LOADER_SCREEN_H

#include <stdbool.h>
#include <stdint.h>

enum { UI_LOADER_IDLE, UI_LOADER_RECEIVING, UI_LOADER_DONE, UI_LOADER_FAILED };

typedef struct {
    uint8_t state;
    const char *version;  // "loader 4 slot A"
    const char *why;      // why the loader stayed: "key held at power-on", "asked over USB", "no committed image"...
    bool can_start;       // an intact main image is committed: F1 starts it
    uint32_t received, length;  // RECEIVING: bytes in order so far, of the announced length
    const char *detail;   // FAILED: the loader's reason
} ui_loader_view_t;

void ui_loader_screen(const ui_loader_view_t *v);

#endif
