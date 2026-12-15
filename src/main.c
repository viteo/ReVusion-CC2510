// ReVusion: open firmware for Vusion CC2510 e-paper labels
// (TI CC2510F32 + NXP NT3H2111 NFC tag + Pervasive Displays BWR panel).
// The board profile in src/board/board.h selects geometry and panel commands.
//
// The label sleeps in PM3 with everything unpowered; the NTAG field-detect
// pin wakes it when a phone arrives. Then it serves the phone:
//   - images, sent over NTAG SRAM pass-through (see xfer.h / PROTOCOL.md),
//     are stored in the SPI flash and drawn at once;
//   - NDEF Text records, written with any NFC app, are drawn as a note
//     (see gfx.h) once the phone has left, if the text changed.
// E-paper keeps its picture without power, so nothing is redrawn at boot.

#include "art.h"
#include "board/led.h"
#include "board/power.h"
#include "diag.h"
#include "imgstore.h"
#include "rotate.h"
#include "gfx.h"
#include "hal/hal.h"
#include "hal/time.h"
#include "ntag.h"
#include "xfer.h"
#include <assert.h>

#define FW_VERSION "1.1"
#define FW_VERSION_NUM 0x11

// Panel temperature for the waveform. The CC2510 sensor would need a
// per-board calibration; the labels are meant for indoor use.
#define EPD_TEMPERATURE_C 20

#define TEXT_MAX 500
static __xdata char text[TEXT_MAX + 1];

// Help note (a single-space text, and the reply to "@N"): what the tag
// accepts. Images and art are always native; "@N" only turns notes.
#define STR2(x) #x
#define STR(x) STR2(x)
static __code const char help_text[] = "# " BOARD_NAME " v" FW_VERSION "\n"
                                      "NFC: image or text\n"
                                      "'-' list item\n"
                                      "!'!' red line\n"
                                      "@N: rotate 0/90/180/270 " STR(BOARD_PANEL_WIDTH) "x" STR(BOARD_PANEL_HEIGHT)"\n";

static_assert(sizeof(help_text) <= sizeof(text), "help string exceeds text buffer");

// Mix ADC thermal noise, timer phase, retained counters and CC2510 RND LFSR
// into a 32-bit seed so every phone tap yields a fresh random pattern.
static uint32_t random_seed(void)
{
    uint32_t s = time_ms() ^ diag.wakes ^ diag.runs;
    uint8_t i;
    for (i = 0; i < 8; i++)
    {
        ADCCON3 = 0x3E; // internal 1.25 V ref, 12-bit, temp sensor
        while (!(ADCCON1 & 0x80))
        {
        }
        s = (s << 5) + s;
        s ^= ADCL;
        s ^= T3CNT;
        RNDL = (uint8_t)s | 1;
        ADCCON1 = (ADCCON1 & ~0x0C) | 0x04; // clock hardware LFSR
        s ^= RNDH;
    }
    return s;
}

static void draw_note(__xdata const char *t)
{
    layout_note(t);
    display_rows(gfx_render_row, EPD_TEMPERATURE_C);
}

static void draw_art(uint8_t mode)
{
    art_init(mode, random_seed());
    epd_update(art_render_row, EPD_TEMPERATURE_C); // native order, no rotation
}

// Draw the newest stored image: it is in native panel order, so it streams
// straight to the panel.
static void display_image(void)
{
    int8_t slot = imgstore_latest(0);
    if (slot < 0)
        return;
    imgstore_select(slot);
    epd_update(imgstore_render_row, EPD_TEMPERATURE_C);
}

// ---- persisted settings in the NTAG's last user block (PROTOCOL.md) ----
// The block survives image and OTA updates and NDEF rewrites (ntag.h).
// Sender apps read the native panel size before an image transfer; the
// rotation code is informational (the tag uses it for notes) and lets a
// sender pre-rotate its upright content.
#define CFG_MAGIC0 0x56 // 'V'
#define CFG_MAGIC1 0x52 // 'R'

static __xdata uint8_t cfg_buf[NTAG_CFG_BYTES];

// Write the current rotation and native panel size to the settings block.
static void config_save(void)
{
    uint8_t i;
    for (i = 0; i < NTAG_CFG_BYTES; i++)
        cfg_buf[i] = 0xFF;
    cfg_buf[0] = CFG_MAGIC0;
    cfg_buf[1] = CFG_MAGIC1;
    cfg_buf[2] = view_code;
    cfg_buf[3] = (uint8_t)~view_code;
    cfg_buf[4] = (uint8_t)EPD_WIDTH;
    cfg_buf[5] = (uint8_t)(EPD_WIDTH >> 8);
    cfg_buf[6] = (uint8_t)EPD_HEIGHT;
    cfg_buf[7] = (uint8_t)(EPD_HEIGHT >> 8);
    ntag_write_block(NTAG_CFG_BLOCK, cfg_buf);
}

// Apply the stored rotation, if any. An empty block is filled with the
// effective setting (the board default) so senders always find it, and the
// panel size fields are refreshed when they are stale (the size is derived
// from the board, not from the setting).
static void config_load(void)
{
    if (!ntag_read_block(NTAG_CFG_BLOCK, cfg_buf))
        return;
    if (cfg_buf[0] != CFG_MAGIC0 || cfg_buf[1] != CFG_MAGIC1 ||
        (uint8_t)~cfg_buf[2] != cfg_buf[3] || cfg_buf[2] > 3)
    {
        config_save();
        return;
    }
    view_set(cfg_buf[2]);
    if (cfg_buf[4] != (uint8_t)EPD_WIDTH || cfg_buf[5] != (uint8_t)(EPD_WIDTH >> 8) ||
        cfg_buf[6] != (uint8_t)EPD_HEIGHT || cfg_buf[7] != (uint8_t)(EPD_HEIGHT >> 8))
        config_save();
}

// "@0|90|180|270": the panel rotation, 0 = native scan order. Applies,
// persists and consumes the command. Returns true when handled.
static bool rot_command(__xdata const char *text, int16_t len)
{
    uint16_t deg = 0;
    uint8_t i;

    // NDEF writers often append a line end: ignore trailing blanks
    while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r' || text[len - 1] == ' '))
        len--;
    if (len < 2 || text[0] != '@')
        return false;
    for (i = 1; i < len; i++)
    {
        if (text[i] < '0' || text[i] > '9')
            return false;
        deg = (uint16_t)(deg * 10 + (uint16_t)(text[i] - '0'));
    }
    if (deg != 0 && deg != 90 && deg != 180 && deg != 270)
        return false;
    view_set(view_code_from_degrees(deg));
    config_save();
    ntag_clear_ndef(); // the command is consumed, not content
    return true;
}

// Reads the NDEF text and its hardware CRC-16 (only used to notice a change)
static int16_t read_text(__xdata uint16_t *crc)
{
    int16_t i, len = ntag_read_text(text, TEXT_MAX);
    crc_reset();
    for (i = 0; i < len; i++)
        crc_feed(text[i]);
    *crc = crc_get();
    return len;
}

void main(void)
{
    static __xdata bool text_shown;
    static __xdata uint16_t shown_crc;
    int16_t text_len;
    __xdata uint16_t text_crc;
    uint8_t i;

    clock_init();
    time_init();
    view_init(BOARD_DEFAULT_ROTATION);
    irq_enable();
    wdt_start();

    if (diag.magic != DIAG_MAGIC || diag.version != FW_VERSION_NUM)
    {
        for (i = 0; i < sizeof(diag); i++)
            ((volatile __xdata uint8_t *)&diag)[i] = 0;
        diag.magic = DIAG_MAGIC;
        diag.version = FW_VERSION_NUM;
    }
    if (RESET_CAUSE() == RESET_WDT)
        diag.wdt_resets++;

    led_blink(LED_WHITE, 2, 40, 120);

    for (;;)
    {
        // sleeping switches everything off
        power_sleep_until_field(NFC_FIELD_PRESENT);
        diag.wakes++;

        power_nfc_flash_rail(true);
        config_load();
        led_blink(LED_BLUE, 1, 60, 0); // "phone seen"

        switch (xfer_session())
        {
        case XFER_FW:
            led_off();
            power_nfc_flash_rail(false);
            irq_disable();
            for (;;)
            { // watchdog resets into bootloader to apply the staged image
            }
        case XFER_IMAGE:
            // The image replaces the NDEF text: clear NTAG EEPROM so the next tap
            // won't redraw it. If clearing fails, keep its CRC as "shown" to avoid
            // overwriting the image with stale text on the next tap.
            text_len = read_text(&text_crc);
            if (ntag_clear_ndef())
            {
                text_shown = false;
            }
            else
            {
                text_shown = (text_len > 0);
                shown_crc = text_crc;
            }
            led_off();
            display_image();
            break;
        case XFER_TIMEOUT:
            diag.idle_timeouts++;
            // fall through: NDEF text writes bypass SRAM pass-through
        case XFER_NONE: // no completed transfer: check the NDEF text
            text_len = read_text(&text_crc);
            if (text_len == NTAG_I2C_ERR)
            {
                led_blink(LED_RED, 3, 120, 120); // I2C error
            }
            else if (text_len == 1 && text[0] == '%')
            {
                text_shown = false;
                led_blink(LED_GREEN, 2, 120, 120);
                draw_art(ART_RANDOM);
            }
            else if (text_len > 0 && (!text_shown || text_crc != shown_crc))
            {
                bool cmd = rot_command(text, text_len);
                bool help = cmd || (text_len == 1 && text[0] == ' ');
                shown_crc = text_crc;
                text_shown = !help;
                led_blink(LED_GREEN, 2, 120, 120); // "new text, redrawing"
                if (help)
                {
                    __xdata char *p = text;
                    __code const char *s = help_text;
                    while ((*p++ = *s++) != 0)
                    {
                    }
                }
                draw_note(text);
            }
            power_sleep_until_field(NFC_FIELD_GONE);
            break;
        default:
            break;
        }
    }
}
