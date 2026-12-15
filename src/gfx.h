#ifndef GFX_H
#define GFX_H

#include "font.h"
#include <stdint.h>

// Frame-bufferless graphics: shapes are recorded in a display list and
// rasterised row by row while the image is streamed to the panel
// (the CC2510 has 4 KB of RAM, one BWR frame is 30 KB).
// Later items paint over earlier ones. Text background is transparent.

#define GFX_WHITE 0
#define GFX_BLACK 1
#define GFX_RED 2

// Text size = the line (cell) height in pixels. The text font is drawn with
// a round pen about size / 11 wide, at least 2 px (1-pixel lines nearly
// vanish on this panel), and one pixel wider for red text (red strokes
// look thinner than black ones). Sizes 12..120.

void gfx_clear(void);
// Filled rectangle. Returns 0 if the display list is full.
uint8_t gfx_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint8_t color);
// `len` characters of `s` (font.h character set) with the top-left corner
// of the first character's cell at x, y.
// The string is NOT copied: it must stay valid until the image is drawn.
// Returns 0 if the display list is full.
uint8_t gfx_text(uint16_t x, uint16_t y, __xdata const char *s, uint8_t len, uint8_t size,
                 uint8_t color);
// Width of the text in pixels, as gfx_text() sets it
uint16_t gfx_text_width(__xdata const char *s, uint8_t len, uint8_t size);
// For word wrapping: the advance width of a character in font units, and
// the most font units that fit in `px` pixels at `size`
uint8_t gfx_advance(char c);
uint16_t gfx_units_in(uint8_t size, uint16_t px);
// Middle row of a character's ink in its cell at `size`, e.g. 'x' for
// centring a bullet on the lowercase letters, 'H' on the capitals
uint8_t gfx_glyph_mid(uint8_t size, char c);

// Lays out a text note into the display list (call gfx_render_row
// afterwards). The text is word-wrapped and set in the largest font size
// that fits the whole screen: a short quote comes out big and centered, a
// long list small and left-aligned. Light markup, at the start of a line:
//   "# Title"   the line on a red bar: white text, black with "!"
//   "- item"    bullet ("* item" too); wrapped lines are indented
//   "!text"     the line is red (combines with a bullet: "!- item")
// A bar on the first line sits at the top of the screen, on the last at the
// bottom. Empty lines are kept as spacing. `text` must be in xdata memory,
// must be 0-terminated and must stay valid until the image is drawn.
void layout_note(__xdata const char *text);

// Row source for epd_update()
void gfx_render_row(void);

// Shared scratch buffer backed by gfx's display list storage (576 B on MCU).
// Valid for temporary use when no display list is active (between gfx_clear()
// calls, e.g. while rendering art).
#define GFX_SCRATCH_SIZE 576
extern __xdata uint8_t gfx_scratch[];

#endif
