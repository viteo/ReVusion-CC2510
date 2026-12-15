#ifndef EPD_H
#define EPD_H

#include "board/board.h"
#include <stdint.h>

// EPD_* is the panel's native scan order: images and art are drawn there.
// LOGICAL_* is the upright note canvas: text is laid out upright and turned
// onto the panel at scanout (rotate.c: the deployment rotation can change).
#define EPD_WIDTH BOARD_PANEL_WIDTH
#define EPD_HEIGHT BOARD_PANEL_HEIGHT
#define EPD_ROW_BYTES (EPD_WIDTH / 8)
#define EPD_BUF_BYTES BOARD_MAX_ROW_BYTES
#define EPD_PLANE_SIZE ((uint16_t)EPD_ROW_BYTES * EPD_HEIGHT)

#define LOGICAL_WIDTH view_w
#define LOGICAL_HEIGHT view_h
#define LOGICAL_ROW_BYTES view_rb
// Same area, whichever way the canvas is turned.
#define LOGICAL_PLANE_SIZE EPD_PLANE_SIZE

// The upright content canvas: the panel's native scan order turned by the
// deployment rotation. Defined in rotate.c.
extern uint8_t view_code; // effective rotation / 90, 0..3
extern uint16_t view_w;
extern uint16_t view_h;
extern uint8_t view_rb; // view_w / 8
#define view_transpose() (view_code & 1)
#define view_mirror() (view_code == 2)

// 0, 90, 180, 270 degrees; any other value is treated as 0.
void view_init(uint16_t rotation);
// Rotation in degrees -> code 0..3 (0 = native scan order).
uint8_t view_code_from_degrees(uint16_t rotation);
// Same, as a code: 0..3 = 0, 90, 180, 270 degrees.
void view_set(uint8_t code);

// Row source: called once per row of each plane. It must fill
// epd_row_buf[0..EPD_ROW_BYTES-1] for row epd_cur_row of plane epd_cur_plane.
// plane 0 = black plane (bit 1 = black), plane 1 = red plane (bit 1 = red).
// White = 0/0, black = 1/0, red = 0/1. MSB = leftmost pixel.
// (SDCC/mcs51 can't pass several arguments through function pointers,
// hence the globals.)
typedef void (*epd_row_fn)(void);
extern __xdata uint8_t epd_row_buf[EPD_BUF_BYTES];
extern uint8_t epd_cur_plane;
extern uint16_t epd_cur_row;

// Full global update. Returns 0 on success, else the stage that timed out.
uint8_t epd_update(epd_row_fn source, uint8_t temperature_c);

#endif
