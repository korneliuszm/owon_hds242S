// Where a screen's first draw spends its time, logged once per screen: the cycle counter around the draw, split by
// gfx.c into clear, fills and lines, and text; the rest is the screen's own work (widgets, number formatting).
#ifndef UI_TIME_H
#define UI_TIME_H

enum { UI_TIME_SCOPE, UI_TIME_METER, UI_TIME_GEN };

void ui_time_begin(int screen);  // before the draw; does nothing after the screen's first
void ui_time_end(int screen);    // after it: the log line

#endif
