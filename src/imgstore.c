#include "imgstore.h"
#include "epd.h"
#include "flash.h"
#include <assert.h>

static_assert(IMG_SLOTS <= 127, "slot index is int8_t");

static __xdata img_header_t up_hdr; // header of the running upload
static __xdata int8_t up_slot = -1;
static __xdata uint32_t up_data;     // flash address of the upload's payload
static __xdata uint32_t up_pos;      // payload bytes written
static __xdata uint32_t up_erased;   // payload offset up to which sectors are erased
static __xdata uint32_t render_base; // data address of the selected slot

#define SLOT_BASE(s) ((uint32_t)(s) * IMG_SLOT_SIZE)

int8_t imgstore_latest(__xdata img_header_t *hdr)
{
    static __xdata img_header_t h;
    static __xdata uint32_t best_seq;
    int8_t s, best = -1;
    uint8_t i;
    best_seq = 0;

    for (s = 0; s < IMG_SLOTS; s++)
    {
        flash_read(SLOT_BASE(s), (__xdata uint8_t *)&h, sizeof(h));
        if (h.magic == IMG_MAGIC && h.width == EPD_WIDTH && h.height == EPD_HEIGHT &&
            h.length != 0 && h.length <= IMG_MAX_DATA && (best < 0 || h.seq > best_seq))
        {
            best = s;
            best_seq = h.seq;
            if (hdr)
            {
                __xdata uint8_t *dst = (__xdata uint8_t *)hdr;
                __xdata const uint8_t *src = (__xdata const uint8_t *)&h;
                for (i = 0; i < sizeof(h); i++)
                    dst[i] = src[i];
            }
        }
    }
    return best;
}

bool imgstore_begin(uint16_t width, uint16_t height, uint8_t format, uint32_t length)
{
    static __xdata img_header_t last;
    int8_t newest;
    if (length == 0 || length > IMG_MAX_DATA)
        return false;

    newest = imgstore_latest(&last);
    // Ring = wear levelling. Increment and wrap: cheaper than a modulo on
    // 8051, and it does not require IMG_SLOTS to be a power of two.
    up_slot = newest < 0 ? 0 : (uint8_t)(newest + 1);
    if (up_slot >= IMG_SLOTS)
        up_slot = 0;
    up_hdr.magic = IMG_MAGIC;
    up_hdr.seq = newest < 0 ? 1 : last.seq + 1;
    up_hdr.width = width;
    up_hdr.height = height;
    up_hdr.format = format;
    up_hdr.reserved[0] = up_hdr.reserved[1] = up_hdr.reserved[2] = 0xFF;
    up_hdr.length = length;
    up_pos = 0;

    // sector 0 of the slot holds the header: erasing it invalidates the
    // (oldest) image in this slot before we start writing
    up_data = SLOT_BASE(up_slot) + IMG_DATA_OFFSET;
    flash_erase_sector(SLOT_BASE(up_slot));
    up_erased = FLASH_SECTOR - IMG_DATA_OFFSET;
    return true;
}

bool imgstore_write(__xdata const uint8_t *data, uint16_t len)
{
    static __xdata uint32_t end; // xdata: avoids spills into internal RAM
    end = up_pos + len;
    if (up_slot < 0 || end > up_hdr.length)
        return false;
    // erase further sectors lazily as the data reaches them
    while (end > up_erased)
    {
        flash_erase_sector(up_data + up_erased);
        up_erased += FLASH_SECTOR;
    }
    flash_write(up_data + up_pos, data, len);
    up_pos = end;
    return true;
}

int8_t imgstore_commit(void)
{
    int8_t slot = up_slot;
    if (slot < 0 || up_pos != up_hdr.length)
        return -1;
    flash_write(SLOT_BASE(slot), (__xdata uint8_t *)&up_hdr, sizeof(up_hdr));
    up_slot = -1;
    return slot;
}

void imgstore_select(int8_t slot) { render_base = SLOT_BASE(slot) + IMG_DATA_OFFSET; }

uint32_t imgstore_data_addr(int8_t slot) { return SLOT_BASE(slot) + IMG_DATA_OFFSET; }

void imgstore_render_row(void)
{
    // Images are stored in the native panel orientation.
    uint16_t offset = (uint16_t)epd_cur_plane * EPD_PLANE_SIZE +
                      epd_cur_row * EPD_ROW_BYTES;
    flash_read(render_base + offset, epd_row_buf, EPD_ROW_BYTES);
}
