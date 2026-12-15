#include "rotate.h"
#include "epd.h"
#include "flash.h"
#include "hal/hal.h"
#include "imgstore.h"
#include <stdbool.h>

// The content canvas is upright for the viewer; the panel scans in its own
// order (rotation 0). Images and art bypass this module: they are drawn in
// native panel order. For notes at 90/270 a native row is one bit-column of
// the note, so the note is rendered into the image store first and
// transposed here while it streams. For 180 a native row is a note row
// reversed, so no store is needed.

static __xdata uint32_t plane_base;
// One bit-column: as long as the longest panel side.
static __xdata uint8_t column[BOARD_MAX_ROW_BYTES * 8];
static epd_row_fn mirror_src;

// ---- deployment rotation and canvas ----

uint8_t view_code;
uint16_t view_w;
uint16_t view_h;
uint8_t view_rb;

void view_set(uint8_t code)
{
    view_code = code & 3;
    if (view_transpose())
    {
        view_w = BOARD_PANEL_HEIGHT;
        view_h = BOARD_PANEL_WIDTH;
    }
    else
    {
        view_w = BOARD_PANEL_WIDTH;
        view_h = BOARD_PANEL_HEIGHT;
    }
    view_rb = (uint8_t)(view_w / 8);
}

uint8_t view_code_from_degrees(uint16_t rotation)
{
    return rotation == 90 ? 1 : rotation == 180 ? 2 : rotation == 270 ? 3 : 0;
}

void view_init(uint16_t rotation)
{
    view_set(view_code_from_degrees(rotation));
}

static uint8_t bitrev(uint8_t b)
{
    b = (uint8_t)(((b & 0xF0) >> 4) | ((b & 0x0F) << 4));
    b = (uint8_t)(((b & 0xCC) >> 2) | ((b & 0x33) << 2));
    return (uint8_t)(((b & 0xAA) >> 1) | ((b & 0x55) << 1));
}

// Reverse bit and byte order of the row: the 180-degree mirror.
static void mirror_row(void)
{
    uint8_t i = 0, j = (uint8_t)(EPD_ROW_BYTES - 1);
    uint8_t a;
    for (; i < j; i++, j--)
    {
        a = bitrev(epd_row_buf[i]);
        epd_row_buf[i] = bitrev(epd_row_buf[j]);
        epd_row_buf[j] = a;
    }
    if (i == j)
        epd_row_buf[i] = bitrev(epd_row_buf[i]);
}

static void mirror_render_row(void)
{
    uint16_t row = epd_cur_row;
    epd_cur_row = (uint16_t)(LOGICAL_HEIGHT - 1 - row);
    mirror_src();
    epd_cur_row = row;
    mirror_row();
}

static epd_row_fn rotate_source(epd_row_fn source)
{
    if (!view_mirror())
        return source;
    mirror_src = source;
    return mirror_render_row;
}

static void rotate_select(int8_t slot)
{
    if (view_transpose())
        plane_base = imgstore_data_addr(slot);
    else
        imgstore_select(slot);
}

static void rotate_render_row(void)
{
    uint16_t row_y, x, col;
    uint8_t i, bit;
    bool rev = view_code == 3;

    if (!view_transpose())
    {
        if (view_mirror())
        {
            mirror_src = imgstore_render_row;
            mirror_render_row();
        }
        else
        {
            imgstore_render_row();
        }
        return;
    }

    col = rev ? (uint16_t)(LOGICAL_WIDTH - 1 - epd_cur_row) : epd_cur_row;
    bit = (uint8_t)(0x80 >> (col & 7));
    if ((epd_cur_row & 7) == 0)
    {
        flash_read_stride(plane_base + (uint32_t)epd_cur_plane * LOGICAL_PLANE_SIZE + (col >> 3),
                          LOGICAL_ROW_BYTES, column, LOGICAL_HEIGHT);
        wdt_feed();
    }
    for (i = 0; i < EPD_ROW_BYTES; i++)
        epd_row_buf[i] = 0;
    for (row_y = 0; row_y < LOGICAL_HEIGHT; row_y++)
    {
        if (column[row_y] & bit)
        {
            x = rev ? row_y : (uint16_t)(LOGICAL_HEIGHT - 1 - row_y);
            epd_row_buf[x >> 3] |= (uint8_t)(0x80 >> (x & 7));
        }
    }
}

// ---- draw pipeline ----

// Render the note into the image store, one plane after the other.
// Returns the slot, or -1.
static int8_t store_rows(epd_row_fn source)
{
    uint8_t plane;
    if (!imgstore_begin(LOGICAL_WIDTH, LOGICAL_HEIGHT, IMG_FMT_RAW_BWR,
                        2UL * LOGICAL_PLANE_SIZE))
        return -1;
    for (plane = 0; plane < 2; plane++)
    {
        epd_cur_plane = plane;
        for (epd_cur_row = 0; epd_cur_row < LOGICAL_HEIGHT; epd_cur_row++)
        {
            wdt_feed();
            source();
            if (!imgstore_write(epd_row_buf, LOGICAL_ROW_BYTES))
                return -1;
        }
    }
    return imgstore_commit();
}

void display_rows(epd_row_fn source, uint8_t temperature_c)
{
    int8_t slot;

    if (!view_transpose())
    {
        epd_update(rotate_source(source), temperature_c);
        return;
    }
    slot = store_rows(source);
    if (slot >= 0)
    {
        rotate_select(slot);
        epd_update(rotate_render_row, temperature_c);
    }
}
