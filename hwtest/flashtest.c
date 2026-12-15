// Flash image path test:
//   1. check SPI flash JEDEC ID           (red blinks forever if wrong)
//   2. render a test screen row by row INTO the image store (dim blue LED)
//   3. commit (writes the slot header)
//   4. find the newest image and draw it FROM flash: the screen is the check
//   5. green = OK, red = error. diag.dbg = {JEDEC id, slot<<24|seq, -}
// Every run uses the next slot of the image-store ring (wear levelling).

#include "board/led.h"
#include "board/power.h"
#include "diag.h"
#include "epd.h"
#include "gfx.h"
#include "hal/hal.h"
#include "hal/time.h"
#include "imgstore.h"
#include "flash.h"
#include <string.h>

static __xdata char note[160];
static __xdata uint8_t note_len;

static void put(const char *s)
{
    while (*s)
        note[note_len++] = *s++;
}

static void put_u32(uint32_t v)
{
    char buf[11];
    uint8_t i = sizeof(buf);
    buf[--i] = 0;
    do
    {
        buf[--i] = '0' + (uint8_t)(v % 10);
        v /= 10;
    } while (v);
    put(buf + i);
}

static void fail(uint8_t code)
{
    diag.error = 0x80 | code;
    while (1)
    {
        led_blink(LED_RED, code, 200, 300);
        delay_ms(1500);
    }
}

void main(void)
{
    static __xdata img_header_t hdr;
    uint32_t id;
    int8_t slot;
    uint8_t plane;

    clock_init();
    time_init();
    view_init(0);
    irq_enable();
    if (diag.magic != DIAG_MAGIC)
    {
        memset((__xdata uint8_t *)&diag, 0, sizeof(diag));
        diag.magic = DIAG_MAGIC;
    }
    diag.error = 0;
    P0 = BIT(0); // panel off until epd_update
    P0DIR |= BIT(0);

    power_nfc_flash_rail(true);
    id = flash_jedec_id();
    diag.dbg[0] = id;
    if ((uint8_t)(id >> 16) != FLASH_JEDEC_MFG_WINBOND)
        fail(1);

    // where will this image go? (newest + 1, see imgstore_begin)
    slot = imgstore_latest(&hdr);
    put("# STORED IN FLASH\n"
        "Rendered row by row into the W25X10, then streamed back "
        "to the panel.\n\n!SLOT ");
    put_u32(slot < 0 ? 0 : (slot + 1) % IMG_SLOTS);
    put(" of ");
    put_u32(IMG_SLOTS);
    put("\n- image #");
    put_u32(slot < 0 ? 1 : hdr.seq + 1);
    note[note_len] = 0;
    layout_note(note);

    // 2. render into flash
    led_set(LED_BLUE, 1);
    if (!imgstore_begin(EPD_WIDTH, EPD_HEIGHT, IMG_FMT_RAW_BWR, 2UL * EPD_PLANE_SIZE))
        fail(2);
    for (plane = 0; plane < 2; plane++)
    {
        epd_cur_plane = plane;
        for (epd_cur_row = 0; epd_cur_row < EPD_HEIGHT; epd_cur_row++)
        {
            gfx_render_row();
            if (!imgstore_write(epd_row_buf, EPD_ROW_BYTES))
                fail(3);
        }
    }

    // 3. commit
    led_set(LED_CYAN, 1);
    if (imgstore_commit() < 0)
        fail(4);

    // 4. newest image, drawn from flash
    slot = imgstore_latest(&hdr);
    if (slot < 0)
        fail(5);
    diag.dbg[1] = ((uint32_t)slot << 24) | (hdr.seq & 0xFFFFFF);
    led_off();
    imgstore_select(slot);
    epd_update(imgstore_render_row, 25);
    if (diag.error)
        fail(6);

    power_nfc_flash_rail(false);
    while (1)
        led_blink(LED_GREEN, 1, 100, 2900);
}
