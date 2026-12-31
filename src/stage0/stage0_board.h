// The one board a stage 0 is built for, fixed at compile time: the 512 KB one stays the page installed on the units.
// Only stage 0 and slots.c's slots_app_ok, which only stage 0 calls, use these; every other file asks boardmap.c.
#ifndef STAGE0_BOARD_H
#define STAGE0_BOARD_H

#include "layout.h"

#ifdef STAGE0_1M
#define STAGE0_BASE STAGE0_BASE_1M
#define STAGE0_VERSION STAGE0_VERSION_1M
#define APP_BASE APP_BASE_1M
#define APP_MAX APP_MAX_1M
#else
#define STAGE0_BASE STAGE0_BASE_512K
#define STAGE0_VERSION STAGE0_VERSION_512K
#define APP_BASE APP_BASE_512K
#define APP_MAX APP_MAX_512K
#endif

#endif
