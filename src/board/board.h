#ifndef BOARD_H
#define BOARD_H

// One firmware source, several tag boards.
//
// A board ID is the name printed on the tag:
//
//   <model code>-<size>-<colour>       e.g. gl340-42-bwr
//
// Code outside src/board/ must use the view and capability macros
// (epd.h, BOARD_MAX_ROW_BYTES), never test a board ID. Adding a board is
// then a matter of adding a block here, not of editing the application.
// Board IDs and panel parts appear only in this file.
//
// A board specifies the panel's native size, its default deployment rotation
// and its EPD command profile. The upright content canvas is derived from the
// rotation at runtime (rotate.c); an NFC text command "@N" overrides the
// default and is stored on the tag.
//
//   gl340-42-bwr: VUSION 4.2 BWR GL340
//          Pervasive Displays 4.17" BWR (VE2417ES054, film E, driver 05)
//          400x300, landscape, scanned as-is.
//   gu440-26-bwr: VUSION 2.6 BWR GU440 (RFRTx024A)
//          Pervasive Displays 2.66" BWR (SE2266FS093)
//          152x296, mounted 90 degrees rotated in the case: content 296x152.

#if defined(BOARD_GU440_26_BWR)

#define BOARD_NAME "VUSION 2.6 BWR GU440"
#define BOARD_PANEL_WIDTH 152
#define BOARD_PANEL_HEIGHT 296
#define BOARD_DEFAULT_ROTATION 90 // how the panel sits in the tag case

// Panel command profile (src/epd.c): UC81xx-style controller.
#define BOARD_EPD_PSR0 0xCF
#define BOARD_EPD_PSR1 0x8D
#define BOARD_EPD_REFRESH_CMD 0x11
#define BOARD_EPD_REFRESH_USE_DATA 1
#define BOARD_EPD_POWER_ON_USE_DATA 1
#define BOARD_EPD_INVERT_BLACK 0
#define BOARD_EPD_BUSY_SETTLE_MS 200
#define BOARD_EPD_EXTRA_RESET 1 // 1-5-10-5-1 ms reset pulse train
#define BOARD_EPD_POST_RESET_MS 0
#define BOARD_EPD_BUSY_AFTER_RESET 1
#define BOARD_EPD_BUSY_AFTER_SOFT_RESET 1

#elif defined(BOARD_GL340_42_BWR)

#define BOARD_NAME "VUSION 4.2 BWR GL340"
#define BOARD_PANEL_WIDTH 400
#define BOARD_PANEL_HEIGHT 300
#define BOARD_DEFAULT_ROTATION 0

// Panel command profile (src/epd.c): UC81xx-style controller.
#define BOARD_EPD_PSR0 0x0F
#define BOARD_EPD_PSR1 0x89
#define BOARD_EPD_REFRESH_CMD 0x12
#define BOARD_EPD_REFRESH_USE_DATA 0
#define BOARD_EPD_POWER_ON_USE_DATA 0
#define BOARD_EPD_INVERT_BLACK 1
#define BOARD_EPD_BUSY_SETTLE_MS 0
#define BOARD_EPD_EXTRA_RESET 0 // 5-10-5 ms reset pulse train
#define BOARD_EPD_POST_RESET_MS 5
#define BOARD_EPD_BUSY_AFTER_RESET 0
#define BOARD_EPD_BUSY_AFTER_SOFT_RESET 0

#else
#error "Board not defined"
#endif

// A row buffer must hold both the native row (panel driver) and a content row
// (renderer, image store): the longest side of the panel.
#define BOARD_MAX_ROW_BYTES                      \
    ((BOARD_PANEL_WIDTH > BOARD_PANEL_HEIGHT      \
          ? BOARD_PANEL_WIDTH                    \
          : BOARD_PANEL_HEIGHT) / 8)
#endif
