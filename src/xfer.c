#include "xfer.h"
#include "board/led.h"
#include "epd.h"
#include "flash_layout.h"
#include "hal/hal.h"
#include "hal/time.h"
#include "imgstore.h"
#include "ntag.h"
#include "flash.h"

static __xdata uint8_t frame[64];
static __xdata uint32_t expected_len, received;
static __xdata uint16_t next_seq;
static __xdata uint8_t state;
static __xdata bool is_fw;
static __xdata uint32_t fw_erased;

// A phone left lying on the label keeps the field up: give up after this
// long without a frame (the caller then sleeps until the field is gone).
#define IDLE_TIMEOUT_MS 30000

static uint16_t le16(uint8_t i) { return frame[i] | ((uint16_t)frame[i + 1] << 8); }
static uint32_t le32(uint8_t i) { return le16(i) | ((uint32_t)le16(i + 2) << 16); }

static void status(uint8_t s)
{
    state = s;
    ntag_reg_write(NTAG_REG_LAST_NDEF, 0xFF, s);
}

static void error(uint8_t s)
{
    status(s);
    led_set(LED_RED, LED_DIM);
}

// ---- decoded output: buffered in 64-byte blocks, then into the image store
// 256 bytes = one flash page; the image data starts page-aligned in its
// slot, so every flush is exactly one page program.
#define OUT_SIZE 256
static __xdata uint8_t out[OUT_SIZE];
static __xdata uint16_t out_n;
static __xdata bool overflow;

static bool out_flush(void)
{
    static __xdata uint16_t end;
    uint16_t i;
    bool ok;
    if (!out_n)
        return true;
    if (is_fw)
    {
        for (i = 0; i < out_n; i++)
            crc_feed(out[i]);
        end = received + out_n;
        while (end > fw_erased)
        {
            flash_erase_sector(OTA_FLASH_BASE + OTA_DATA_OFFSET + fw_erased);
            fw_erased += FLASH_SECTOR;
        }
        flash_write(OTA_FLASH_BASE + OTA_DATA_OFFSET + received, out, out_n);
        ok = true;
    }
    else
    {
        ok = imgstore_write(out, out_n);
    }
    received += out_n;
    out_n = 0;
    return ok;
}

static bool emit(uint8_t b)
{
    if (received + out_n >= expected_len)
    {
        overflow = true; // more decoded data than announced
        return true;
    }
    out[out_n++] = b;
    return out_n < OUT_SIZE || out_flush();
}

// ---- PackBits decoder (TIFF/Apple): header n = 0..127 -> n+1 literal
// bytes follow; n = 129..255 -> next byte repeated 257-n times; 128 = no-op.
// State is kept across frames.
#define PB_HEADER 0
#define PB_LITERAL 1
#define PB_REPEAT 2
static __xdata uint8_t xfer_fmt, pb_state, pb_left;

static bool packbits_feed(uint8_t b)
{
    uint8_t i;
    switch (pb_state)
    {
    case PB_HEADER:
        if (b < 128)
        {
            pb_left = b + 1;
            pb_state = PB_LITERAL;
        }
        else if (b > 128)
        {
            pb_left = (uint8_t)(257 - b);
            pb_state = PB_REPEAT;
        }
        return true;
    case PB_LITERAL:
        if (--pb_left == 0)
            pb_state = PB_HEADER;
        return emit(b);
    default: // PB_REPEAT: fill the output buffer in blocks
        pb_state = PB_HEADER;
        while (pb_left)
        {
            uint16_t room = OUT_SIZE - out_n;
            uint8_t k = pb_left < room ? pb_left : (uint8_t)room;
            if (received + out_n + k > expected_len)
            {
                overflow = true;
                return true;
            }
            for (i = 0; i < k; i++)
                out[out_n + i] = b;
            out_n += k;
            pb_left -= k;
            if (out_n == OUT_SIZE && !out_flush())
                return false;
        }
        return true;
    }
}

// XFER_IMAGE or XFER_FW once a transfer is committed
static uint8_t handle_frame(void)
{
    switch (frame[0])
    {
    case 0x01:
    { // BEGIN
        uint16_t w = le16(2), h = le16(4);
        uint8_t fmt = frame[6];
        uint32_t len = le32(7);
        bool fw = (fmt == XFER_FMT_FW_RAW || fmt == XFER_FMT_FW_PACKBITS);
        if (frame[1] != 1 || (fw ? (w != 0 || h != 0 || len == 0 || len > BOOT_MAX_SIZE)
                                 : (w != EPD_WIDTH || h != EPD_HEIGHT ||
                                    (fmt != XFER_FMT_RAW && fmt != XFER_FMT_PACKBITS) ||
                                    len != 2UL * EPD_PLANE_SIZE)))
        {
            error(XFER_STATUS_ERR_FORMAT);
            return XFER_NONE;
        }
        led_blink(LED_BLUE, 1, 5, 0);
        is_fw = fw;
        if (fw)
        {
            flash_erase_sector(OTA_FLASH_BASE);
            fw_erased = FLASH_SECTOR - OTA_DATA_OFFSET;
            crc_reset();
            xfer_fmt = (fmt == XFER_FMT_FW_PACKBITS) ? XFER_FMT_PACKBITS : XFER_FMT_RAW;
        }
        else
        {
            // the store always holds the decoded raw image
            if (!imgstore_begin(w, h, IMG_FMT_RAW_BWR, len))
            {
                error(XFER_STATUS_ERR_FLASH);
                return XFER_NONE;
            }
            xfer_fmt = fmt;
        }
        pb_state = PB_HEADER;
        out_n = 0;
        overflow = false;
        expected_len = len;
        received = 0;
        next_seq = 0;
        status(XFER_STATUS_RECEIVING);
        return XFER_NONE;
    }
    case 0x02:
    { // DATA
        uint16_t seq = le16(1);
        uint8_t n = frame[3];
        uint8_t i;
        bool ok = true;
        if (state != XFER_STATUS_RECEIVING)
            return XFER_NONE; // after an error: ignore until a new BEGIN
        if (next_seq && seq + 1 == next_seq)
            return XFER_NONE; // retransmission of the last frame
        if (seq != next_seq)
        {
            error(XFER_STATUS_ERR_SEQ);
            return XFER_NONE;
        }
        if (n == 0 || n > 60)
        {
            error(XFER_STATUS_ERR_FRAME);
            return XFER_NONE;
        }
        for (i = 0; i < n && ok; i++)
            ok = xfer_fmt == XFER_FMT_RAW ? emit(frame[4 + i]) : packbits_feed(frame[4 + i]);
        if (!ok)
        {
            error(XFER_STATUS_ERR_FLASH);
            return XFER_NONE;
        }
        if (overflow)
        {
            error(XFER_STATUS_ERR_FRAME);
            return XFER_NONE;
        }
        next_seq++;
        // progress pulse; the delay runs after the frame was taken from
        // SRAM, so it cannot stall the phone's transfer
        if ((next_seq & 31) == 0)
            led_blink(LED_BLUE, 1, 5, 0);
        return XFER_NONE;
    }
    case 0x03:
    { // END
        int8_t slot;
        if (state != XFER_STATUS_RECEIVING || !out_flush() || received != expected_len ||
            pb_state != PB_HEADER)
        {
            error(XFER_STATUS_ERR_FRAME);
            return XFER_NONE;
        }
        if (is_fw)
        {
            static __xdata ota_hdr_t hdr;
            uint16_t crc = crc_get();
            if (crc != le16(1))
            {
                error(XFER_STATUS_ERR_CRC);
                return XFER_NONE;
            }
            hdr.magic = OTA_MAGIC;
            hdr.length = (uint16_t)expected_len;
            hdr.crc16 = crc;
            flash_write(OTA_FLASH_BASE, (__xdata const uint8_t *)&hdr, sizeof(hdr));
            led_set(LED_GREEN, LED_DIM);
            return XFER_FW;
        }
        slot = imgstore_commit();
        if (slot < 0)
        {
            error(XFER_STATUS_ERR_FLASH);
            return XFER_NONE;
        }
        led_set(LED_GREEN, LED_DIM);
        return XFER_IMAGE;
    }
    case 0x04: // ABORT
        status(XFER_STATUS_READY);
        led_off();
        return XFER_NONE;
    default:
        error(XFER_STATUS_ERR_FRAME);
        return XFER_NONE;
    }
}

uint8_t xfer_session(void)
{
    int16_t ns;
    uint16_t last_field = time_ms(), last_frame = last_field;
    uint8_t result = XFER_NONE;

    ntag_passthrough(true);
    status(XFER_STATUS_READY);

    // Stay while the field is there; tolerate short gaps (Android presence
    // checks / reader polling) of up to 1 s.
    while (time_ms() - last_field < 1000)
    {
        wdt_feed();
        if (time_ms() - last_frame > IDLE_TIMEOUT_MS)
        {
            result = XFER_TIMEOUT;
            break;
        }
        ns = ntag_reg_read(NTAG_REG_NS);
        if (ns < 0)
        {
            delay_ms(2);
            continue;
        }
        if (ns & NS_RF_FIELD_PRESENT)
            last_field = time_ms();
        if (ns & NS_SRAM_I2C_READY)
        {
            bool got = ntag_read_sram(frame);
            last_frame = time_ms();
            if (got)
            {
                uint8_t r = handle_frame();
                if (r != XFER_NONE)
                {
                    result = r;
                    break;
                }
            }
        }
    }

    ntag_passthrough(false);
    if (result == XFER_NONE || result == XFER_TIMEOUT)
        led_off();
    return result;
}
