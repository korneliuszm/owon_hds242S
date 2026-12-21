// Every screen ui_preview draws, drawn again in bands of FRAME_BAND_ROWS rows (frame.c's way): each band must equal
// those rows of the whole frame, and no band may write past its buffer. ui_preview.c is compiled with its screen
// calls renamed to the band_* functions here (tests/CMakeLists.txt), and its main to preview_main.
#include <stdio.h>
#include <string.h>

#include "frame.h"
#include "ui/gen_screen.h"
#include "ui/gfx.h"
#include "ui/loader_screen.h"
#include "ui/menu.h"
#include "ui/meter_screen.h"
#include "ui/scope_screen.h"
#include "ui/autouart_screen.h"

int preview_main(int argc, char **argv);

enum { K_SCOPE, K_METER, K_GEN, K_LOADER, K_MENU, K_AUTO_UART };
struct call {
    int kind;
    const void *a, *b;
};
static struct call list[4];  // a screen, then the menus drawn over it
static int nlist, screens, failures;

#define BAND_BYTES (FRAME_BAND_ROWS * GFX_W / 2)
#define GUARD 64
static uint8_t band[GUARD + BAND_BYTES + GUARD];

static void play(void) {
    for (int i = 0; i < nlist; i++) {
        const struct call *c = &list[i];
        if (c->kind == K_SCOPE) ui_scope_draw(c->a, c->b);
        else if (c->kind == K_METER) ui_meter_draw(c->a);
        else if (c->kind == K_GEN) ui_gen_draw(c->a);
        else if (c->kind == K_LOADER) ui_loader_screen(c->a);
        else if (c->kind == K_AUTO_UART) ui_autouart_draw(c->a);
        else ui_menu_draw(c->a);
    }
}

#ifdef BOARD_HDS242S_V12
static int leans;
// Entries as the V12 FPGA stores a frame (frame.c): runs of one value of at most 255 pixels, high nibble first
static uint32_t entries(const uint8_t *f) {
    uint32_t n = 0, len = 0, prev = 0x100;
    for (int i = 0; i < GFX_H * GFX_W / 2; i++) {
        for (int k = 0; k < 2; k++) {
            uint32_t v = k ? f[i] & 0x0FU : f[i] >> 4U;
            if (v != prev || len == 255U) {
                n++;
                len = 0;
                prev = v;
            }
            len++;
        }
    }
    return n;
}
#endif

static void verify(void) {
    uint8_t *frame = gfx_frame();
    screens++;
    for (int y0 = 0; y0 < GFX_H; y0 += FRAME_BAND_ROWS) {
        memset(band, 0xA5, sizeof band);
        gfx_band(band + GUARD, y0, FRAME_BAND_ROWS);
        play();
        bool guards = true;
        for (int i = 0; i < GUARD; i++) guards = guards && band[i] == 0xA5 && band[GUARD + BAND_BYTES + i] == 0xA5;
        if (!guards || memcmp(band + GUARD, frame + y0 * (GFX_W / 2), BAND_BYTES)) {
            failures++;
            fprintf(stderr, "FAIL screen %d (kind %d, %d calls), band at row %d:%s\n", screens, list[0].kind, nlist, y0,
                    guards ? " pixels differ" : " wrote outside the band");
        }
    }
    gfx_band(frame, 0, GFX_H);
#ifdef BOARD_HDS242S_V12
    // A frame past the V12 FPGA's store goes out lean (frame.c): that one must fit
    if (entries(frame) > FRAME_ENTRIES_MAX) {
        static uint8_t lean[GFX_H * GFX_W / 2];
        gfx_band(lean, 0, GFX_H);
        gfx_lean = true;
        play();
        gfx_lean = false;
        uint32_t n = entries(lean);
        leans++;
        if (n > FRAME_ENTRIES_MAX) {
            failures++;
            fprintf(stderr, "FAIL screen %d (kind %d): %lu entries even lean, over %u\n", screens, list[0].kind,
                    (unsigned long)n, FRAME_ENTRIES_MAX);
        }
        gfx_band(frame, 0, GFX_H);
    }
#endif
}

void band_autouart(const struct au_view *v) {
    list[0] = (struct call){K_AUTO_UART, v, 0};
    nlist = 1;
    ui_autouart_draw(v);
    verify();
}
void band_scope(const ui_scope_view_t *v, const ui_menu_t *m) {
    list[0] = (struct call){K_SCOPE, v, m};
    nlist = 1;
    ui_scope_draw(v, m);
    verify();
}
void band_meter(const ui_meter_view_t *v) {
    list[0] = (struct call){K_METER, v, 0};
    nlist = 1;
    ui_meter_draw(v);
    verify();
}
void band_gen(const ui_gen_view_t *v) {
    list[0] = (struct call){K_GEN, v, 0};
    nlist = 1;
    ui_gen_draw(v);
    verify();
}
void band_loader(const ui_loader_view_t *v) {
    list[0] = (struct call){K_LOADER, v, 0};
    nlist = 1;
    ui_loader_screen(v);
    verify();
}
void band_menu(const ui_menu_t *m) {
    if (nlist >= 4) nlist = 1;
    list[nlist++] = (struct call){K_MENU, m, 0};
    ui_menu_draw(m);
    verify();
}

int main(int argc, char **argv) {
    int rc = preview_main(argc, argv);
    printf("%d screens drawn in bands of %d rows, %d band failures\n", screens, FRAME_BAND_ROWS, failures);
#ifdef BOARD_HDS242S_V12
    printf("%d screens over the V12 FPGA's frame store, sent lean\n", leans);
#endif
    return rc ? rc : failures ? 1 : 0;
}
