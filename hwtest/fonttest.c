// Font/layout test: draws a text note set by the PC, without NFC.
//
// The PC writes the note into retained SRAM over the debugger, then resets:
//   0xFD40  0x7E (magic), then the text in the firmware character set
//           (font.h), 0-terminated, at most TEXT_MAX bytes
// tools/fonttest.py does that from a UTF-8 file. The magic is cleared
// before drawing, so a stray reset doesn't draw again.
// Results: diag.error = first failed stage, diag.dbg[0] = 1 when done,
// dbg[1] = layout time (ms), dbg[2] = time to rasterise all rows of both
// planes once (ms, a dry run before the real update).

#include "board/led.h"
#include "diag.h"
#include "rotate.h"
#include "epd.h"
#include "gfx.h"
#include "hal/hal.h"
#include "hal/time.h"
#include <string.h>

#define TEXT_MAGIC 0x7E
#define TEXT_MAX 500
static __xdata __at(0xFD40) volatile uint8_t mailbox[2 + TEXT_MAX];

static __xdata char text[TEXT_MAX + 1];

void main(void)
{
    uint16_t i;
    uint8_t ok = 0;

    clock_init();
    time_init();
    view_init(BOARD_DEFAULT_ROTATION);
    irq_enable();
    if (diag.magic != DIAG_MAGIC)
    {
        memset((__xdata uint8_t *)&diag, 0, sizeof(diag));
        diag.magic = DIAG_MAGIC;
    }
    diag.error = 0;
    diag.dbg[0] = 0;
    P0 = BIT(0); // panel off until epd_update
    P0DIR |= BIT(0);

    if (mailbox[0] == TEXT_MAGIC)
    {
        for (i = 0; i < TEXT_MAX && mailbox[1 + i]; i++)
            text[i] = mailbox[1 + i];
        text[i] = 0;
        ok = 1;
    }
    mailbox[0] = 0;

    if (ok)
    {
        uint32_t t0 = time_ms();
        layout_note(text);
        diag.dbg[1] = time_ms() - t0;
        t0 = time_ms();
        for (epd_cur_plane = 0; epd_cur_plane < 2; epd_cur_plane++)
            for (epd_cur_row = 0; epd_cur_row < LOGICAL_HEIGHT; epd_cur_row++)
            {
                gfx_render_row();
                wdt_feed();
            }
        diag.dbg[2] = time_ms() - t0;
        display_rows(gfx_render_row, 25);
        diag.dbg[0] = 1;
    }

    // epd_update's wdt_feed() calls have enabled the watchdog: keep feeding
    while (1)
    {
        led_blink(diag.error ? LED_RED : LED_GREEN, 1, 30, 0);
        for (i = 0; i < 30; i++)
        {
            wdt_feed();
            delay_ms(100);
        }
    }
}
