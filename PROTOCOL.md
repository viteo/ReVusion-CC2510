# NFC image/OTA transfer protocol (v1)

Images and OTA firmware updates are sent over the NT3H2111's **SRAM pass-through** (NFC -> I2C, 64-byte SRAM at NFC pages `0xF0..0xFF`); the NDEF EEPROM area stays untouched for text notes.

## Transport and flow control

Session registers at NFC page `0xEC` (`READ 0xEC`, 16 bytes):

| Byte | Register | Use |
|------|----------|-----|
| `0` | `NC_REG` | bit 6 (`0x40`) is `1` while pass-through is active |
| `1` | `LAST_NDEF_BLOCK` | status mailbox (`XFER_STATUS_*`) |
| `6` | `NS_REG` | bit 4 (`0x10`) is `1` while the 64-byte SRAM holds unread data for the MCU |

1. Poll `READ 0xEC` until `(b[0] & 0x40) != 0` and `b[1] == 0x01` (`READY`).
2. `FAST_WRITE` (`A6 F0 FF <64 bytes>`); shorter frames are zero-padded.
3. Poll until `(b[6] & 0x10) == 0`; `b[1]` in `0xE1..0xE5` is an error.
4. Repeat for `BEGIN`, all `DATA` and `END`. A duplicate of the previous `seq` is acknowledged and ignored. The label times out after 30 s without   a frame.

## Frames

64 bytes, little-endian, zero-padded. Fields in order, each `size name`:

| Type | Frame | Fields |
|------|-------|--------|
| `0x01` | `BEGIN` | `1 type`, `1 ver=1`, `2 width`, `2 height` (native panel size; `0` for OTA), `1 format` (`0` image raw, `1` image PackBits, `2` fw raw, `3` fw PackBits), `4 length` (decoded bytes: `30000` image, `1..29696` app) |
| `0x02` | `DATA` | `1 type`, `2 seq`, `1 n` (`1..60`), `n data` |
| `0x03` | `END` | `1 type`, `2 crc16` (OTA only, `0x0000` for images) |
| `0x04` | `ABORT` | `1 type`; resets the receiver to `READY` |

## Status mailbox (`READ 0xEC` byte 1)

| Code | Meaning |
|------|---------|
| `0x01` | `READY`: pass-through active, waiting for `BEGIN` |
| `0x02` | `RECEIVING`: `BEGIN` accepted |
| `0xE1` | bad frame type/length, trailing PackBits state, length mismatch |
| `0xE2` | out-of-order `DATA` sequence number |
| `0xE3` | unsupported version, dimensions, format or size |
| `0xE4` | OTA CRC-16 mismatch |
| `0xE5` | SPI flash write/commit failure |

After `END` is consumed the label may power off the NTAG or reboot at any moment: tag loss or a reboot means success, mailbox errors are best effort.

## Image payload and compression

`EPD_WIDTH × EPD_HEIGHT` in native panel scan order, 1 bpp, black plane then red plane (`EPD_PLANE_SIZE` bytes each). Rows are `EPD_WIDTH / 8` bytes wide, top-to-bottom, MSB = leftmost pixel, `1` = black/red, red overrides black. The tag does not rotate images: senders pre-rotate upright content and use the native size.

PackBits (`format` 1 or 3), standard TIFF/Apple, across concatenated `DATA` chunks: `0..127` copy the next `n + 1` literal bytes, `129..255` repeat the next byte `257 - n` times, `128` no-op.

## Tag settings block

The last user-memory block (`0x37`, NFC page `0xDC`) holds the native panel size; unused bytes are `0xFF`, multi-byte values little-endian:

| Offset | Size | Field |
|--------|------|-------|
| `0` | 1 | magic `'V'` (`0x56`) |
| `1` | 1 | magic `'R'` (`0x52`) |
| `2` | 1 | rotation code `0..3` = `0`, `90`, `180`, `270` (`0` = native scan order) |
| `3` | 1 | bitwise complement of the rotation code (validity check) |
| `4` | 2 | native panel width |
| `6` | 2 | native panel height |

`BEGIN.width/height` must match. The rotation code is informational for senders (how the panel sits in the case); the payload is always native. The firmware writes the block on the first tap and whenever `@N` is applied.

## OTA firmware CRC-16

For `format` = 2 or 3, `END.crc16` is the CC2510 hardware CRC-16 (poly `0x8005`, init `0xFFFF`, MSB-first, no reflection, no final XOR) over the decoded `build/app-ota-<board>.bin`:

```python
crc = 0xFFFF
for b in app_bin:
    crc ^= b << 8
    for _ in range(8):
        crc = ((crc << 1) ^ 0x8005) & 0xFFFF if (crc & 0x8000) else (crc << 1) & 0xFFFF
```

On `END` being consumed, the label reboots via watchdog into the 2 KB bootloader, which flashes the OTA region into internal flash (`0x0800..`) and boots it.
