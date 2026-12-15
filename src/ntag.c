#include "ntag.h"
#include "board/i2c.h"
#include "font.h"
#include "hal/hal.h"
#include "hal/time.h"

#define NTAG_ADDR 0x55
#define I2C_W ((uint8_t)(NTAG_ADDR << 1))
#define I2C_R ((uint8_t)((NTAG_ADDR << 1) | 1))

// User memory: I2C blocks 0x01..0x37 (NFC pages 0x04..0xDF), 880 bytes.
// The last block holds firmware settings (NTAG_CFG_BLOCK), so NDEF text is
// read from the blocks before it.
#define USER_FIRST_BLOCK 0x01
#define USER_BYTES ((NTAG_CFG_BLOCK - 1) * 16)

// Start a transfer and send the memory address (block, or 0xFE + register)
static bool i2c_begin(uint8_t mema)
{
    i2c_start();
    if (i2c_write(I2C_W) && i2c_write(mema))
        return true;
    i2c_stop();
    return false;
}

// Addresses the NTAG: a memory block, or register space (0xFE) plus `reg`.
static bool ntag_begin(uint8_t mema, int16_t reg)
{
    if (!i2c_begin(mema))
        return false;
    if (reg >= 0 && !i2c_write((uint8_t)reg))
    {
        i2c_stop();
        return false;
    }
    return true;
}

// Reads n bytes from a block or register; false on NACK.
static bool ntag_read_bytes(uint8_t mema, int16_t reg, __xdata uint8_t *buf, uint8_t n)
{
    uint8_t i;
    if (!ntag_begin(mema, reg))
        return false;
    i2c_stop();
    i2c_start();
    if (!i2c_write(I2C_R))
    {
        i2c_stop();
        return false;
    }
    for (i = 0; i < n; i++)
        buf[i] = i2c_read(i < n - 1);
    i2c_stop();
    return true;
}

static bool read_block(uint8_t block, __xdata uint8_t *buf16)
{
    uint8_t tries;
    // The tag NACKs I2C while the RF side owns the memory: retry. The delay
    // sits in the loop increment so that `continue` waits too.
    for (tries = 0; tries < 5; tries++, delay_ms(10))
        if (ntag_read_bytes(block, -1, buf16, 16))
            return true;
    return false;
}

static bool write_block(uint8_t block, __xdata const uint8_t *buf16)
{
    uint8_t i, tries;
    bool ok;
    for (tries = 0; tries < 5; tries++, delay_ms(10))
    {
        if (!ntag_begin(block, -1))
            continue;
        ok = true;
        for (i = 0; i < 16; i++)
            ok &= i2c_write(buf16[i]);
        i2c_stop();
        if (ok)
        {
            delay_ms(5); // EEPROM write cycle (4.1 ms)
            return true;
        }
    }
    return false;
}

// ---- NDEF reader: byte access to user memory through a one-block cache

static __xdata uint8_t blk[16];
static __xdata uint8_t blk_no;
static __xdata bool io_error;

static uint8_t nd(uint16_t pos)
{
    uint8_t b;
    if (pos >= USER_BYTES)
        return 0;
    b = USER_FIRST_BLOCK + (uint8_t)(pos >> 4);
    if (b != blk_no)
    {
        if (!read_block(b, blk))
        {
            io_error = true;
            return 0;
        }
        blk_no = b;
    }
    return blk[pos & 15];
}

// Decode one UTF-8 character starting at *p into the firmware's character
// set (font.h).
static uint8_t utf8_char(__xdata uint16_t *p, uint16_t end)
{
    uint8_t c = nd((*p)++);
    uint16_t cp;
    uint8_t n;
    if (c < 0x80)
        return charset_from_unicode(c);
    if ((c & 0xE0) == 0xC0)
    {
        n = 1;
        cp = c & 0x1F;
    }
    else if ((c & 0xF0) == 0xE0)
    {
        n = 2;
        cp = c & 0x0F;
    }
    else if ((c & 0xF8) == 0xF0)
    {
        n = 3; // 4-byte sequences (emoji): beyond 16 bits, no glyph
        cp = 0;
    }
    else
    {
        return FONT_REPLACEMENT; // stray continuation byte
    }
    while (n-- && *p < end && (nd(*p) & 0xC0) == 0x80)
        cp = (cp << 6) | (nd((*p)++) & 0x3F);
    return c >= 0xF0 ? FONT_REPLACEMENT : charset_from_unicode(cp);
}

int16_t ntag_read_text(__xdata char *out, uint16_t max)
{
    // __xdata: keeps these out of the scarce internal RAM (not time-critical)
    __xdata uint16_t pos = 0, end, out_len = 0, payload_len, p, q, pend;
    __xdata uint8_t t, hdr, type_len, id_len, status;
    bool last;

    blk_no = 0xFF;
    io_error = false;

    // find the NDEF message TLV (0x03), skipping NULL / lock / memory TLVs
    for (;;)
    {
        t = nd(pos);
        if (io_error)
            return NTAG_I2C_ERR;
        if (t == 0x03)
            break;
        if (t == 0xFE || pos >= 64)
            return NTAG_NO_TEXT;
        pos += t ? 2 + nd(pos + 1) : 1;
    }
    if (nd(pos + 1) == 0xFF)
    {
        end = ((uint16_t)nd(pos + 2) << 8) | nd(pos + 3);
        pos += 4;
    }
    else
    {
        end = nd(pos + 1);
        pos += 2;
    }
    end = end > USER_BYTES - pos ? USER_BYTES : pos + end;

    // walk the records; all positions are checked against `end`
    do
    {
        if (pos + 3 > end)
            break;
        hdr = nd(pos++);
        type_len = nd(pos++);
        if (hdr & 0x10)
        { // SR: 1-byte payload length
            payload_len = nd(pos++);
        }
        else
        { // 4-byte length: the high half must be 0 here
            if (nd(pos) || nd(pos + 1))
                break;
            payload_len = ((uint16_t)nd(pos + 2) << 8) | nd(pos + 3);
            pos += 4;
        }
        id_len = (hdr & 0x08) ? nd(pos++) : 0;
        p = pos + type_len + id_len; // payload start
        if (p > end || payload_len > end - p)
            break;
        last = hdr & 0x40; // ME

        // TNF 1 (well-known), type "T" = Text record, UTF-8
        if ((hdr & 0x07) == 0x01 && type_len == 1 && nd(pos) == 'T' && payload_len)
        {
            status = nd(p);
            if (!(status & 0x80))
            {
                q = p + 1 + (status & 0x3F); // skip status + language code
                pend = p + payload_len;
                if (out_len && out_len < max)
                    out[out_len++] = '\n';
                while (q < pend && out_len < max)
                {
                    uint8_t c = utf8_char(&q, pend);
                    if (c >= ' ' || c == '\n')
                    {
                        out[out_len++] = c;
                    }
                    else
                    {
                        __code const char *s = charset_expansion(c);
                        while (*s && out_len < max)
                            out[out_len++] = *s++;
                    }
                }
                if (io_error)
                    return NTAG_I2C_ERR;
            }
        }
        pos = p + payload_len;
    } while (!last);

    out[out_len] = 0;
    if (io_error)
        return NTAG_I2C_ERR;
    return out_len ? (int16_t)out_len : NTAG_NO_TEXT;
}

bool ntag_clear_ndef(void)
{
    uint8_t i;
    for (i = 0; i < 16; i++)
        blk[i] = 0;
    blk[0] = 0x03; // NDEF TLV, length 0
    blk[2] = 0xFE; // terminator
    blk_no = 0xFF;
    return write_block(USER_FIRST_BLOCK, blk);
}

int16_t ntag_reg_read(uint8_t rega)
{
    static __xdata uint8_t v;
    return ntag_read_bytes(0xFE, rega, &v, 1) ? v : -1;
}

bool ntag_read_block(uint8_t block, __xdata uint8_t *buf16)
{
    return read_block(block, buf16);
}

bool ntag_write_block(uint8_t block, __xdata const uint8_t *buf16)
{
    return write_block(block, buf16);
}

bool ntag_reg_write(uint8_t rega, uint8_t mask, uint8_t value)
{
    bool ok;
    if (!ntag_begin(0xFE, rega))
        return false;
    ok = i2c_write(mask) && i2c_write(value);
    i2c_stop();
    return ok;
}

bool ntag_passthrough(bool on)
{
    return ntag_reg_write(NTAG_REG_NC, NC_PTHRU_ON | NC_TRANSFER_DIR,
                          on ? (NC_PTHRU_ON | NC_TRANSFER_DIR) : NC_TRANSFER_DIR);
}

bool ntag_read_sram(__xdata uint8_t *buf64)
{
    uint8_t b;
    bool ok = true;
    for (b = 0; b < 4; b++)
        if (!read_block(0xF8 + b, buf64 + 16 * b))
        {
            ok = false;
            break;
        }
    // Reading the last SRAM block hands the SRAM back to NFC; also drop the
    // I2C memory lock so the phone can access the rest of the tag at once.
    // Do it after a failed read too, or the phone side stays locked out.
    ntag_reg_write(NTAG_REG_NS, NS_I2C_LOCKED, 0);
    return ok;
}
