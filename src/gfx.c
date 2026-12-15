#include "gfx.h"
#include "epd.h"
#include <assert.h>
#include <stdbool.h>

#define ITEM_RECT 1
#define ITEM_TEXT 2

typedef struct
{
    uint8_t type;
    uint8_t color;
    uint16_t x, y;
    union
    {
        struct
        {
            uint16_t w, h;
        } rect;
        struct
        {
            uint8_t size, h;
            __xdata const char *text; // xdata: avoids 3-byte generic pointers
            uint8_t len;
        } text;
    } data;
} item_t;

// The display list storage doubles as the shared scratch buffer (art.c), so
// keep as many items as GFX_SCRATCH_SIZE needs.
#define GFX_MAX_ITEMS ((GFX_SCRATCH_SIZE + sizeof(item_t) - 1) / sizeof(item_t))

__xdata uint8_t gfx_scratch[GFX_MAX_ITEMS * sizeof(item_t)];
static_assert(sizeof(gfx_scratch) >= GFX_SCRATCH_SIZE, "gfx_scratch smaller than GFX_SCRATCH_SIZE");
#define items ((__xdata item_t *)gfx_scratch)
static __xdata uint8_t item_count;

void gfx_clear(void) { item_count = 0; }

static __xdata item_t *new_item(uint8_t type, uint16_t x, uint16_t y, uint8_t color)
{
    __xdata item_t *it;
    if (item_count >= GFX_MAX_ITEMS)
        return 0;
    it = &items[item_count++];
    it->type = type;
    it->color = color;
    it->x = x;
    it->y = y;
    return it;
}

uint8_t gfx_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint8_t color)
{
    __xdata item_t *it = new_item(ITEM_RECT, x, y, color);
    if (!it)
        return 0;
    it->data.rect.w = w;
    it->data.rect.h = h;
    return 1;
}

// ---- text metrics -----------------------------------------------------------

// Stroke font at size (line height) L: pen width w = L / 11 rounded, at
// least 2 px; the cell holds the design height plus the pen, so the scale is
// (L - w) / height px per design unit, kept as k256 = 256 * scale.
static uint8_t pen_width(uint8_t size)
{
    uint8_t s = size + 5;
    uint8_t d = 11;
    uint8_t w = s / d;
    return w < 2 ? 2 : w;
}

static uint16_t scale256(uint8_t size)
{
    return ((uint16_t)(size - pen_width(size)) << 8) / font_text.height;
}

// The current glyph of the stroke font (font.h). xdata: SDCC would
// otherwise spill into the scarce internal RAM.
static __xdata uint8_t g_len, g_adv, g_ymin, g_ymax;
static __code const uint8_t *g_code;

static void load_glyph(uint8_t ch, bool need_code)
{
    __code const uint8_t *p;
    uint8_t k;
    if (ch < font_text.first || ch > font_text.last)
        ch = FONT_REPLACEMENT;
    ch -= font_text.first;
    p = font_text.glyphs + (uint16_t)ch * 3;
    g_len = p[0];
    g_adv = p[1] & 31;
    g_ymin = ((p[1] >> 5) | ((p[2] >> 2) & 0x18)) * 2;
    g_ymax = (p[2] & 31) * 2;
    if (!need_code)
        return;
    // the glyphs since the last stored offset follow it
    g_code = font_text.code + font_text.offsets[ch / FONT_OFFSET_STEP];
    k = ch % FONT_OFFSET_STEP;
    for (p -= 3 * k; k; k--, p += 3)
        g_code += p[0];
}

uint8_t gfx_advance(char c)
{
    load_glyph(c, false);
    return g_adv;
}

uint16_t gfx_units_in(uint8_t size, uint16_t px)
{
    uint16_t k, hi, q, rem;
    // (units * k256) >> 8 <= px, exact without 32-bit division (for px <= 4094)
    k = scale256(size);
    hi = (px << 4) + 15;
    q = hi / k;
    rem = ((hi - q * k) << 4) + 15;
    return (q << 4) + rem / k;
}

uint16_t gfx_text_width(__xdata const char *s, uint8_t len, uint8_t size)
{
    uint16_t units = 0;
    uint16_t scale, whole, rem;
    while (len--)
    {
        load_glyph(*s++, false);
        units += g_adv;
    }
    scale = scale256(size);
    whole = units >> 8;
    rem = units & 0xFF;
    return whole * scale + rem * (scale >> 8) +
           ((rem * (scale & 0xFF)) >> 8);
}

uint8_t gfx_glyph_mid(uint8_t size, char c)
{
    load_glyph(c, false);
    return (uint8_t)((((uint16_t)(g_ymin + g_ymax) / 2 * scale256(size)) >> 8) +
                     pen_width(size) / 2);
}

uint8_t gfx_text(uint16_t x, uint16_t y, __xdata const char *s, uint8_t len, uint8_t size,
                 uint8_t color)
{
    __xdata item_t *it = new_item(ITEM_TEXT, x, y, color);
    if (!it)
        return 0;
    it->data.text.size = size;
    it->data.text.h = size;
    it->data.text.text = s;
    it->data.text.len = len;
    return 1;
}

// ---- rasteriser -----------------------------------------------------------

static bool span_set;  // set (1) or clear (0) bits in the current plane
static bool row_dirty; // some bit of the current row buffer is set

// Paint pixels x0..x1 (inclusive) of the current row buffer.
static void span(uint16_t x0, uint16_t x1)
{
    uint8_t b0, b1, m0, m1, i;
    if (x0 >= LOGICAL_WIDTH || x1 < x0)
        return;
    if (x1 >= LOGICAL_WIDTH)
        x1 = LOGICAL_WIDTH - 1;
    if (span_set)
        row_dirty = true;
    b0 = x0 >> 3;
    b1 = x1 >> 3;
    m0 = 0xFF >> (x0 & 7);
    m1 = 0xFF << (7 - (x1 & 7));
    if (b0 == b1)
    {
        m0 &= m1;
        if (span_set)
            epd_row_buf[b0] |= m0;
        else
            epd_row_buf[b0] &= ~m0;
        return;
    }
    if (span_set)
    {
        epd_row_buf[b0] |= m0;
        for (i = b0 + 1; i < b1; i++)
            epd_row_buf[i] = 0xFF;
        epd_row_buf[b1] |= m1;
    }
    else
    {
        epd_row_buf[b0] &= ~m0;
        for (i = b0 + 1; i < b1; i++)
            epd_row_buf[i] = 0x00;
        epd_row_buf[b1] &= ~m1;
    }
}

// span() for signed coordinates (glyphs may overhang the left edge)
static void span_s(int16_t x0, int16_t x1)
{
    if (x1 < 0)
        return;
    span(x0 < 0 ? 0 : (uint16_t)x0, (uint16_t)x1);
}

// ---- stroke font --------------------------------------------------------------
//
// A stroke drawn with a round pen of radius R covers a capsule around every
// segment: the band between the two lines offset by R on either side, and a
// disc at each end. The capsule is convex, so an output row crosses it in
// one interval, whose ends are the leftmost and rightmost of: the row's
// intersections with the two end discs, and with the offset lines where
// these lie within the band. All in Q4 fixed point (1/16 px), relative to
// the item: x from its left edge, y from its top, both scaled by the same
// table of design coordinates, so all glyphs share one grid (no glyph is
// a pixel higher than its neighbour).

// Tables for one size: centreline position (Q4) of every design x (from
// the pen position) and y (from the top of the cell)
#define DESIGN_X 32
#define DESIGN_Y 38             // the cell height 36, ymax rounded up
static __xdata uint8_t t_size;  // the size they are for (0: none)
static __xdata uint16_t t_k256; // scale (see scale256())
static __xdata int16_t xs[DESIGN_X], ys[DESIGN_Y];
// Half widths (Q4) of the pen disc at row distances 0..t_r (Q4)
#define R_MAX 96            // pen 12 px
static __xdata uint8_t t_r; // pen radius they are for (0: none)
static __xdata uint8_t hw[R_MAX + 1];

// Segment geometry from design-unit legs m >= n, i = 16 n / m rounded:
// length = m * 256 / inv_len[i] = m * len_q7[i] / 128
static __code const uint8_t inv_len[17] = {255, 255, 254, 252, 248, 244, 240, 235, 229,
                                           223, 217, 211, 205, 199, 193, 187, 181};
static __code const uint8_t len_q7[17] = {128, 128, 129, 130, 132, 134, 137, 140, 143,
                                          147, 151, 155, 160, 165, 170, 175, 181};
// 32768 / m: 16 n / m = (n * recip[m]) >> 11 (n <= m <= 36)
static __code const uint16_t recip[37] = {
    0,    32768, 16384, 10923, 8192, 6554, 5461, 4681, 4096, 3641, 3277, 2979, 2731,
    2521, 2341,  2185,  2048,  1928, 1820, 1725, 1638, 1560, 1489, 1425, 1365, 1311,
    1260, 1214,  1170,  1130,  1092, 1057, 1024, 993,  964,  936,  910};

static uint8_t isqrt16(uint16_t v)
{
    uint16_t r = 0, b = 0x4000;
    while (b > v)
        b >>= 2;
    while (b)
    {
        if (v >= r + b)
        {
            v -= r + b;
            r = (r >> 1) + b;
        }
        else
        {
            r >>= 1;
        }
        b >>= 2;
    }
    return (uint8_t)r;
}

static void set_tables(uint8_t size, uint8_t r)
{
    uint8_t i;
    int16_t oy;
    uint8_t w = pen_width(size);
    if (size != t_size)
    {
        t_size = size;
        t_k256 = scale256(size);
        for (i = 0; i < DESIGN_X; i++)
            xs[i] = (int16_t)(((int16_t)(i - font_text.xbias) * (int16_t)t_k256) >> 4);
        // pen radius from the top, and the baseline on a pixel boundary: the
        // bottom edge of a stroke along it, (baseline * k + w) px, a whole number
        oy = (int16_t)(((uint16_t)font_text.baseline * t_k256) >> 4) + w * 16; // stroke bottom
        oy = (int16_t)(w * 8) + ((16 - (oy & 15)) & 15);
        for (i = 0; i < DESIGN_Y; i++)
            ys[i] = (int16_t)(((uint16_t)i * t_k256) >> 4) + oy;
    }
    if (r != t_r)
    {
        t_r = r;
        // at least half a pixel: a row that the pen reaches always gets the pixel
        // nearest to its centre, so stroke ends are as high as horizontal strokes
        for (i = 0; i <= r; i++)
        {
            hw[i] = isqrt16((uint16_t)r * r - (uint16_t)i * i);
            if (hw[i] < 8)
                hw[i] = 8;
        }
    }
}

// Per glyph-row values in xdata: few registers, scarce internal RAM
static __xdata int16_t s_yc;       // centre of the output row (Q4, from the item top)
static __xdata int16_t s_pen;      // pen position of the glyph (Q4)
static __xdata uint8_t s_r;        // pen radius (Q4)
static __xdata int16_t s_xl, s_xr; // the row's interval in the current capsule
static __xdata int16_t s_p0, s_p1; // pending output span (pixels), s_p0 > s_p1: none

static void flush_span(void)
{
    if (s_p0 <= s_p1)
        span_s(s_p0, s_p1);
    s_p0 = 1;
    s_p1 = 0;
}

static void disc(int16_t x, int16_t y)
{
    int16_t d = s_yc - y;
    if (d < 0)
        d = -d;
    if (d <= s_r)
    {
        uint8_t h = hw[(uint8_t)d];
        if (x - h < s_xl)
            s_xl = x - h;
        if (x + h > s_xr)
            s_xr = x + h;
    }
}

// The current segment, from (s_ax, s_ay) to (s_bx, s_by) in design units
static __xdata uint8_t s_ax, s_ay, s_bx, s_by;

static void segment(void)
{
    int16_t x0, y0, x1, y1, t, xc;
    uint16_t hwb, mag;
    uint8_t r = s_r, adx, ady, m, n, i, q, oy;
    int8_t dx, dy;
    bool neg;

    y0 = ys[s_ay];
    y1 = ys[s_by];
    if ((y0 > s_yc + r && y1 > s_yc + r) || (y0 < s_yc - r && y1 < s_yc - r))
        return; // the capsule doesn't reach this row
    x0 = s_pen + xs[s_ax];
    x1 = s_pen + xs[s_bx];
    s_xl = 32767;
    s_xr = -32767;
    disc(x0, y0);
    disc(x1, y1);
    dy = (int8_t)(s_by - s_ay);
    if (dy)
    {
        dx = (int8_t)(s_bx - s_ax);
        if (dy < 0)
        { // from top to bottom
            t = x0;
            x0 = x1;
            x1 = t;
            t = y0;
            y0 = y1;
            y1 = t;
            dx = -dx;
            dy = -dy;
        }
        neg = dx < 0;
        adx = neg ? -dx : dx;
        ady = dy;
        if (adx > ady)
        {
            m = adx;
            n = ady;
        }
        else
        {
            m = ady;
            n = adx;
        }
        i = (uint8_t)(((uint16_t)n * recip[m] + 1024) >> 11);
        q = (uint8_t)(((uint16_t)r * inv_len[i]) >> 8); // r * m / length
        // The band's edges are the centreline shifted by hwb = r * length / ady
        // horizontally; their ends are shifted by oy = r * adx / length
        // vertically from the centreline's (down on the left edge if dx > 0).
        hwb = ((uint16_t)r * len_q7[i]) >> 7; // r * length / m
        if (m == ady)
        {
            oy = (uint8_t)(((uint16_t)q * i) >> 4);
        }
        else
        {
            oy = q;
            hwb = hwb * adx / ady;
        }
        // the centreline at this row
        t = s_yc - y0;
        mag = adx ? (uint16_t)(t < 0 ? -t : t) * adx / ady : 0;
        xc = (neg != (t < 0)) ? x0 - (int16_t)mag : x0 + (int16_t)mag;
        t = neg ? -(int16_t)oy : (int16_t)oy;
        if (s_yc >= y0 + t && s_yc <= y1 + t && xc - (int16_t)hwb < s_xl)
            s_xl = xc - (int16_t)hwb;
        if (s_yc >= y0 - t && s_yc <= y1 - t && xc + (int16_t)hwb > s_xr)
            s_xr = xc + (int16_t)hwb;
    }
    if (s_xl > s_xr)
        return;
    // pixels whose centres (16 p + 8) lie in the interval
    {
        int16_t p0 = (s_xl + 7) >> 4, p1 = (s_xr - 8) >> 4;
        if (p0 > p1)
            return;
        if (s_p0 <= s_p1 && p0 <= s_p1 + 1 && p1 + 1 >= s_p0)
        { // touches the pending span
            if (p0 < s_p0)
                s_p0 = p0;
            if (p1 > s_p1)
                s_p1 = p1;
            return;
        }
        flush_span();
        s_p0 = p0;
        s_p1 = p1;
    }
}

static void render_stroke_text(__xdata item_t *it, uint16_t row)
{
    static __xdata uint8_t n, c;
    static __xdata uint32_t pen256; // pen position, 1/256 px
    __code const uint8_t *p, *end;
    uint8_t r;

    r = pen_width(it->data.text.size) * 8;
    if (it->color == GFX_RED)
        r += 8; // a pixel bolder
    set_tables(it->data.text.size, r);
    s_r = r;
    s_yc = (int16_t)(row - it->y) * 16 + 8;
    s_p0 = 1;
    s_p1 = 0;
    pen256 = (uint32_t)it->x << 8;
    for (n = 0; n < it->data.text.len; n++)
    {
        s_pen = (int16_t)(pen256 >> 4);
        if ((uint16_t)(pen256 >> 8) >= LOGICAL_WIDTH)
            break;
        load_glyph(it->data.text.text[n], false);
        pen256 += (uint16_t)g_adv * t_k256;
        if (!g_len || s_yc + r < ys[g_ymin] || s_yc - r > ys[g_ymax])
            continue; // a space, or no ink in this row
        load_glyph(it->data.text.text[n], true);
        p = g_code;
        end = p + g_len;
        while (p < end)
        {
            c = *p++;
            if (c & 0x80)
            {
                s_bx = c & 31;
                s_by = *p++;
                if (c & 0x40)
                { // start of a polyline
                    s_ax = s_bx;
                    s_ay = s_by;
                    continue;
                }
            }
            else
            {
                s_bx = s_ax + c / FONT_DELTA_SPAN - 5;
                s_by = s_ay + c % FONT_DELTA_SPAN - 5;
            }
            segment();
            s_ax = s_bx;
            s_ay = s_by;
        }
        flush_span();
    }
}

void gfx_render_row(void)
{
    static __xdata uint16_t row;
    static __xdata uint8_t plane, i;
    static __xdata item_t *it;
    row = epd_cur_row;
    plane = epd_cur_plane;
    it = items;

    for (i = 0; i < LOGICAL_ROW_BYTES; i++)
        epd_row_buf[i] = 0; // white
    row_dirty = false;

    for (i = 0; i < item_count; i++, it++)
    {
        if (row < it->y ||
            row >= it->y + (it->type == ITEM_RECT ? it->data.rect.h : it->data.text.h))
            continue;
        // painting black sets the black plane and clears the red one, etc.
        span_set = (plane == 0) ? (it->color == GFX_BLACK) : (it->color == GFX_RED);
        if (!span_set && !row_dirty)
            continue; // clearing a row that is still white
        if (it->type == ITEM_RECT)
            span(it->x, it->x + it->data.rect.w - 1);
        else
            render_stroke_text(it, row);
    }
}

// ---- text layout ------------------------------------------------------------

#define MARGIN 10
#define BODY_W (LOGICAL_WIDTH - 2 * MARGIN)

#define F_BULLET 1
#define F_RED 2
#define F_BAR 4

// Candidate line heights (px), largest first: the text font scales to any
// size (gfx.h: 12..120). Small canvases keep the old 96 px cap, taller ones
// may use the big candidates; the fitting loop picks the largest that fits.
static __code const uint8_t sizes[] = {120, 108, 96, 80, 68, 58, 50, 43, 37, 32, 28, 24, 21, 18};
#define N_SIZES (sizeof(sizes) / sizeof(sizes[0]))
#define FIRST_SIZE (LOGICAL_HEIGHT > 300 ? 0 : 2)
#define CENTER_MIN_H 32 // lines this high and up are "big": centered unless a list

static __xdata const char *txt; // the whole text
static __xdata uint16_t pos;    // line iterator
// current logical line
static __xdata uint16_t ln_off, ln_len;
static __xdata uint8_t ln_flags;

// List item markup: a line starting with "-" or "*", with or without a space
static bool is_bullet(char c)
{
    return c == '-' || c == '*';
}

// Advance to the next logical line, markup stripped. False at the end.
static bool next_line(void)
{
    if (!txt[pos])
        return false;
    ln_flags = 0;
    for (;; pos++)
    { // "!" red, "#" bar, in any order
        if (txt[pos] == '!')
            ln_flags |= F_RED;
        else if (txt[pos] == '#')
            ln_flags |= F_BAR;
        else
            break;
    }
    if (is_bullet(txt[pos]))
    {
        ln_flags |= F_BULLET;
        pos++; // a following space is skipped below
    }
    while (txt[pos] == ' ')
        pos++;
    ln_off = pos;
    while (txt[pos] && txt[pos] != '\n')
        pos++;
    ln_len = pos - ln_off;
    while (ln_len && (txt[ln_off + ln_len - 1] == ' ' || txt[ln_off + ln_len - 1] == '\r'))
        ln_len--;
    if (txt[pos])
        pos++; // skip '\n'
    return true;
}

// The current size and the current line's font in it
static __xdata uint8_t ch, gap;  // line height, gap between rows
static __xdata uint8_t lsize;    // size of the current line
static __xdata uint16_t lmax;        // its row width limit, in font units

static void set_size(uint8_t i)
{
    ch = sizes[i];
    gap = ch / 8 < 2 ? 2 : ch / 8;
}

static uint8_t bullet_indent(void) { return (uint16_t)ch * 3 >> 2; }

// Font, size and width limit for the current line at the current size
static void line_font(void)
{
    uint16_t w = BODY_W - ((ln_flags & F_BULLET) ? bullet_indent() : 0);
    lsize = ch;
    lmax = gfx_units_in(lsize, w);
}

// Characters of txt[off..off+len) that go into one row of the current
// line: break at the last space or after the last '-' that fits, else
// hard-break a word that is too long.
static uint8_t row_len(uint16_t off, uint16_t len)
{
    uint16_t w = 0;
    uint8_t k, brk = 0;
    char c;
    if (len > 255)
        len = 255;
    for (k = 0; k < len; k++)
    {
        c = txt[off + k];
        if (c == ' ')
            brk = k; // a space may stick out: it isn't drawn
        w += gfx_advance(c);
        if (w > lmax)
            break;
        if (c == '-')
            brk = k + 1;
    }
    if (k == len)
        return k;
    if (brk)
        return brk;
    return k ? k : 1;
}

// Consume one row of the current line (and the spaces after it)
static uint8_t take_row(void)
{
    uint8_t n = row_len(ln_off, ln_len);
    ln_off += n;
    ln_len -= n;
    while (ln_len && txt[ln_off] == ' ')
    {
        ln_off++;
        ln_len--;
    }
    return n;
}

// Total body rows at the current size; *bullets set if any line is a bullet,
// *edges 1 if the first line is a bar and 2 if the last one is
static uint16_t count_rows(uint16_t start, __xdata bool *bullets, __xdata uint8_t *edges)
{
    uint16_t rows = 0;
    bool first = true;
    *bullets = false;
    *edges = 0;
    pos = start;
    while (next_line())
    {
        if (ln_flags & F_BULLET)
            *bullets = true;
        if (first)
            *edges = (ln_flags & F_BAR) ? 1 : 0;
        *edges = (*edges & 1) | ((ln_flags & F_BAR) ? 2 : 0);
        first = false;
        line_font();
        do
        {
            take_row();
            rows++;
        } while (ln_len);
    }
    return rows;
}

// Height of `rows` rows at the current size
static uint16_t rows_height(uint16_t rows) { return rows ? rows * (ch + gap) - gap : 0; }

void layout_note(__xdata const char *text)
{
    // __xdata: keeps these out of the scarce internal RAM (not time-critical)
    __xdata uint16_t body_h, h, rows, y, x, off, w;
    __xdata uint8_t i, n, color, b, edges;
    __xdata bool bullets, center;

    txt = text;
    gfx_clear();

    body_h = LOGICAL_HEIGHT - 2 * MARGIN;

    // largest size at which everything fits; too much text stays at the
    // smallest, top-aligned and clipped at the bottom
    i = FIRST_SIZE;
    do
    {
        set_size(i);
        rows = count_rows(0, &bullets, &edges);
    } while (rows_height(rows) > body_h && ++i < N_SIZES);
    center = !bullets && ch >= CENTER_MIN_H;

    h = rows_height(rows);
    y = MARGIN;
    if (edges & 1)
        y = 0; // a bar on the first line touches the top, like a title
    else if (h < body_h)
    {
        if (edges & 2)
            y = LOGICAL_HEIGHT - h; // a bar on the last line, the bottom
        else
            y += (body_h - h) / 2; // centre vertically
    }

    pos = 0;
    while (next_line())
    {
        if (y + ch > LOGICAL_HEIGHT)
            return; // clipped
        color = (ln_flags & F_RED) ? GFX_RED : GFX_BLACK;
        if (ln_flags & F_BAR)
            color = (ln_flags & F_RED) ? GFX_BLACK : GFX_WHITE; // text on the bar
        line_font();
        x = MARGIN;
        if ((ln_flags & F_BULLET) && !(ln_flags & F_BAR))
        {
            // square bullet, centred on the lowercase letters of the first row
            b = ch / 5;
            gfx_rect(x + ch / 8, y + gfx_glyph_mid(ch, 'x') - b / 2, b, b, color);
            x += bullet_indent();
        }
        do
        {
            if (y + ch > LOGICAL_HEIGHT)
                return; // clipped
            off = ln_off;
            n = take_row();
            if (ln_flags & F_BAR)
                gfx_rect(0, y, LOGICAL_WIDTH, ch + (ln_len ? gap : 0), GFX_RED);
            while (n && txt[off + n - 1] == ' ') // trailing spaces (for centering)
                n--;
            if (n)
            {
                w = gfx_text_width(txt + off, n, lsize);
                if (!gfx_text(center || (ln_flags & F_BAR) ? (LOGICAL_WIDTH - w) / 2 : x, y,
                              txt + off, n, lsize, color))
                    return; // display list full
            }
            y += ch + gap;
        } while (ln_len);
    }
}
