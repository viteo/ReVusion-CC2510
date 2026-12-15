#ifndef IMGSTORE_H
#define IMGSTORE_H

#include "epd.h"
#include "flash_layout.h"
#include <stdbool.h>
#include <stdint.h>

// Wear-levelled image store in the SPI flash, below the OTA region.
//
// Slots are used as a ring: every new image goes into the slot after the
// newest one, so each 4 KB sector is erased once per IMG_SLOTS uploads
// (W25X10: >=100k erase cycles -> >=300k uploads).
//
// Slot layout: page 0 = header, image data from offset 0x100.
// Starting an upload erases the slot's header sector, so the slot is
// invalid until the header is written LAST, at commit: an interrupted
// upload leaves no header and the next upload picks the same slot again.
// The ring position is the only thing read back later: the image is drawn
// from flash right after the upload and never again (e-paper keeps it).
//
// Formats: IMG_FMT_RAW_BWR = black plane then red plane, 1 bit per pixel,
// rows of width/8 bytes, MSB = leftmost pixel; black 1 = black, red 1 = red.
// Images are stored in native panel scan order (EPD_*, epd.h). Notes are
// staged here too when a 90/270 rotation needs a full-frame transpose buffer.
// (Format byte reserved for future compressed variants.)

// One slot must hold the header plus the largest image this panel can show.
// Round up to a power of two so the slot base is a shift; the slot count
// follows from the image region size (flash_layout.h).
#define IMG_DATA_OFFSET 0x100
#define IMG_SLOT_P2(n)                                                              \
    ((n) <= 0x1000UL   ? 0x1000UL                                                   \
     : (n) <= 0x2000UL ? 0x2000UL                                                   \
     : (n) <= 0x4000UL ? 0x4000UL                                                   \
                       : 0x8000UL)
#define IMG_SLOT_SIZE IMG_SLOT_P2(IMG_DATA_OFFSET + 2UL * EPD_PLANE_SIZE)
#define IMG_SLOTS (IMG_REGION_SIZE / IMG_SLOT_SIZE)
#define IMG_MAX_DATA (IMG_SLOT_SIZE - IMG_DATA_OFFSET)
#define IMG_MAGIC 0x4D493347UL // "G3IM"
#define IMG_FMT_RAW_BWR 0

typedef struct
{
    uint32_t magic;
    uint32_t seq; // increases with every stored image
    uint16_t width;
    uint16_t height;
    uint8_t format;
    uint8_t reserved[3];
    uint32_t length; // payload bytes
} img_header_t;

// Finds the newest image (highest seq among valid headers). Returns the
// slot or -1 and fills *hdr if not null.
int8_t imgstore_latest(__xdata img_header_t *hdr);

// Upload: begin -> write (any chunk sizes, sequential) -> commit.
bool imgstore_begin(uint16_t width, uint16_t height, uint8_t format, uint32_t length);
bool imgstore_write(__xdata const uint8_t *data, uint16_t len);
// Writes the header once all `length` bytes are written. Returns the slot
// of the new (now newest) image, or -1.
int8_t imgstore_commit(void);

// Rendering: select a slot, then use imgstore_render_row as epd row source
void imgstore_select(int8_t slot);
void imgstore_render_row(void);
// Flash address of a slot's payload (for the note transpose, which reads a
// bit-column out of order).
uint32_t imgstore_data_addr(int8_t slot);

#endif
