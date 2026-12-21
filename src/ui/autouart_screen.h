#ifndef AUTOUART_SCREEN_H
#define AUTOUART_SCREEN_H
#include "../autouart_app.h"
struct au_view {
    const struct au_session *session;
    unsigned index, source;
    bool details, busy;
};
void ui_autouart_draw(const struct au_view *v);
#endif
