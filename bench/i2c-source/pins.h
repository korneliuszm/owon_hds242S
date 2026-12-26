// The probe's own leads (yapicoprobe, include/probe-boards/rp2040_zero.h): nothing else is driven but the LED.
// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef PINS_H
#define PINS_H

#define SRC_PIN_SCL 12  // the probe's SWCLK
#define SRC_PIN_SDA 13  // the probe's SWDIO

#define SRC_PIN_LED 16  // the board's WS2812

#endif
