// The bridge-to-scope UART rate: one fixed constant, the same as FreeHDS's src/uart_baud.h
// (UART_LINK_BAUD), which tools/check_layout.py there and tests/test_link_baud.py here compare. No negotiation: the two are
// built and updated together. 921600 is an experiment: build both ends with it (idf.sh ... -DLINK_BAUD=921600, cmake
// -DUART_BAUD=921600) and run tools/baudtest.py.
#pragma once

#ifndef LINK_BAUD
#define LINK_BAUD 1500000  // 460800 until 2026-12-03
#endif
