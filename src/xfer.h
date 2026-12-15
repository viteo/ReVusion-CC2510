#ifndef XFER_H
#define XFER_H

#include <stdint.h>

// Image transfer over NTAG I2C plus SRAM pass-through (NFC -> I2C).
// Protocol v1 (frames, flow control, payload): see PROTOCOL.md.
//
// ---- Protocol v1 (all multi-byte values little-endian) --------------------
// The phone writes 64-byte frames with FAST_WRITE (A6 F0 FF <64 bytes>).
//   BEGIN  01 | ver=01 | width u16 | height u16 | format u8 | length u32 | pad
//   DATA   02 | seq u16 (0,1,2..) | n u8 (1..60) | data[n] | pad
//   END    03 | pad
//   ABORT  04 | pad
// Flow control: after each FAST_WRITE the phone READs page EC (16 bytes)
// and waits until NS_REG (byte 6) bit 4 SRAM_I2C_READY is 0 = the CC2510
// has taken the frame. A repeated DATA frame (same seq as the last one) is
// acknowledged and ignored, so the phone may safely retransmit.
// Status mailbox: byte 1 of page EC (LAST_NDEF_BLOCK session register):
#define XFER_STATUS_READY 0x01      // pass-through on, waiting for BEGIN
#define XFER_STATUS_RECEIVING 0x02  // BEGIN accepted
#define XFER_STATUS_ERR_FRAME 0xE1  // unknown frame / bad length
#define XFER_STATUS_ERR_SEQ 0xE2    // DATA out of order
#define XFER_STATUS_ERR_FORMAT 0xE3 // unsupported size/format
#define XFER_STATUS_ERR_CRC 0xE4
#define XFER_STATUS_ERR_FLASH 0xE5
// (0x03 is retired: don't reuse it)
// Phone: wait for NC_REG.PTHRU_ON and READY (RECEIVING when resuming).
//
// Image: EPD_WIDTH x EPD_HEIGHT BWR (epd.h), native panel scan order = black
// plane then red plane, 1 bpp, rows of EPD_ROW_BYTES, MSB = left,
// black 1 = black, red 1 = red. BEGIN.length is always the DECODED length.
// Transfer formats:
#define XFER_FMT_RAW 0         // DATA frames carry the raw bytes
#define XFER_FMT_PACKBITS 1    // DATA frames carry one PackBits stream
#define XFER_FMT_FW_RAW 2      // firmware binary (w=0, h=0, END has crc16)
#define XFER_FMT_FW_PACKBITS 3 // firmware binary, PackBits

#define XFER_NONE 0    // the field is gone
#define XFER_IMAGE 1   // a new image was committed to the image store
#define XFER_TIMEOUT 2 // field still present, but no frame for 30 s
#define XFER_FW 3      // a new firmware was staged in the SPI flash OTA region

// Runs while a phone is present (NFC/flash rail must be on). Returns when the
// field is gone, or right after an image was committed, or on idle timeout.
uint8_t xfer_session(void);

#endif
