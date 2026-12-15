// Host preview of the note layout: reads text from stdin, runs the real
// layout + rasteriser (src/gfx.c) and writes a PPM image.
//   make preview TEXT=note.txt   -> build/preview.ppm
#include "art.h"
#include "font.h"
#include "epd.h"
#include "gfx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// normally in epd.c
__xdata uint8_t epd_row_buf[EPD_BUF_BYTES];
uint8_t epd_cur_plane;
uint16_t epd_cur_row;

// normally in rotate.c: the host preview does not link the scanout path
uint8_t view_code;
uint16_t view_w, view_h;
uint8_t view_rb;

void view_set(uint8_t code)
{
    view_code = code & 3;
    view_w = view_transpose() ? BOARD_PANEL_HEIGHT : BOARD_PANEL_WIDTH;
    view_h = view_transpose() ? BOARD_PANEL_WIDTH : BOARD_PANEL_HEIGHT;
    view_rb = (uint8_t)(view_w / 8);
}

void view_init(uint16_t rotation)
{
    view_set(rotation == 90 ? 1 : rotation == 180 ? 2 : rotation == 270 ? 3 : 0);
}

static uint8_t parse_mode_arg(const char *s)
{
    if (s[0] >= '0' && s[0] < '0' + ART_COUNT && s[1] == 0)
        return (uint8_t)(s[0] - '0');
    switch (s[0] | 0x20)
    {
    case 'k':
        return ART_KALEIDO;
    case 'j':
        return ART_JULIA;
    case 't':
        return ART_TRUCHET;
    case 'c':
        return ART_CONTOUR;
    case 'm':
        return ART_MOIRE;
    default:
        return ART_RANDOM;
    }
}

int main(int argc, char **argv)
{
    static unsigned char in[4096];
    static char text[2048];
    static uint8_t planes[2][EPD_PLANE_SIZE];
    const char *out_path = "preview.ppm";
    void (*row_fn)(void) = gfx_render_row;

    view_init(BOARD_DEFAULT_ROTATION);

    // optional: --rot 0|90|180|270 (panel rotation), anywhere in the arguments
    for (int i = 1; i + 1 < argc; i++)
        if (strcmp(argv[i], "--rot") == 0)
            view_init((uint16_t)atoi(argv[i + 1]));

    if (argc >= 2 && strcmp(argv[1], "--art") == 0)
    {
        uint8_t mode = argc >= 3 ? parse_mode_arg(argv[2]) : ART_RANDOM;
        uint32_t seed = argc >= 4 ? (uint32_t)strtoul(argv[3], NULL, 0) : (uint32_t)time(NULL);
        if (argc >= 5)
            out_path = argv[4];
        view_init(0); // art is drawn in native panel order
        art_init(mode, seed);
        row_fn = art_render_row;
    }
    else
    {
        size_t n = fread(in, 1, sizeof in - 1, stdin), i = 0, k = 0;
        if (argc > 1)
            out_path = argv[1];

        // UTF-8 -> firmware character set, as src/ntag.c does it
        while (i < n && k < sizeof text - 4)
        {
            unsigned cp = in[i++], extra = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
            if (extra)
                cp &= 0x3F >> extra;
            while (extra-- && i < n)
                cp = (cp << 6) | (in[i++] & 0x3F);
            uint8_t c = charset_from_unicode(cp > 0xFFFF ? 0xFFFF : (uint16_t)cp);
            if (c >= ' ' || c == '\n')
                text[k++] = (char)c;
            else
                for (const char *e = charset_expansion(c); *e; e++)
                    text[k++] = *e;
        }
        text[k] = 0;
        if (strcmp(text, "%") == 0)
        {
            view_init(0); // art is drawn in native panel order
            art_init(ART_RANDOM, (uint32_t)time(NULL));
            row_fn = art_render_row;
        }
        else
        {
            layout_note(text);
        }
    }

    for (epd_cur_plane = 0; epd_cur_plane < 2; epd_cur_plane++)
        for (epd_cur_row = 0; epd_cur_row < LOGICAL_HEIGHT; epd_cur_row++)
        {
            row_fn();
            memcpy(&planes[epd_cur_plane][epd_cur_row * LOGICAL_ROW_BYTES], epd_row_buf,
                   LOGICAL_ROW_BYTES);
        }

    FILE *f = fopen(out_path, "wb");
    if (!f)
        return 1;
    fprintf(f, "P6 %d %d 255\n", LOGICAL_WIDTH, LOGICAL_HEIGHT);
    for (int y = 0; y < LOGICAL_HEIGHT; y++)
        for (int x = 0; x < LOGICAL_WIDTH; x++)
        {
            int i = y * LOGICAL_ROW_BYTES + x / 8, m = 0x80 >> (x & 7);
            static const uint8_t white[3] = {255, 255, 255}, black[3] = {0, 0, 0},
                                 red[3] = {200, 0, 0};
            fwrite((planes[1][i] & m) ? red : (planes[0][i] & m) ? black : white, 1, 3, f);
        }
    fclose(f);
    return 0;
}
