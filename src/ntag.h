#ifndef NTAG_H
#define NTAG_H

#include <stdbool.h>
#include <stdint.h>

// NXP NT3H2111 (NTAG I2C plus 1K).
// Powered by the NFC/flash rail: power_nfc_flash_rail() in board/power.h.

// Reads the NDEF message and concatenates all UTF-8 Text records
// (separated by '\n') into `out` (room for max+1 bytes) as a 0-terminated
// ASCII string: typographic quotes/dashes are mapped to ASCII, any other
// non-ASCII character becomes '?'. Returns the text length, NTAG_NO_TEXT
// if there is no text, or NTAG_I2C_ERR on I2C error.
#define NTAG_NO_TEXT -1
#define NTAG_I2C_ERR -2
int16_t ntag_read_text(__xdata char *out, uint16_t max);

// Overwrite the NDEF area with an empty NDEF message (03 00 FE)
bool ntag_clear_ndef(void);

// Session registers (I2C block 0xFE). From NFC they appear on page 0xEC:
// byte 0 NC_REG, 1 LAST_NDEF_BLOCK, 2 SRAM_MIRROR_BLOCK, 3 WDT_LS,
// 4 WDT_MS, 5 I2C_CLOCK_STR, 6 NS_REG.
#define NTAG_REG_NC 0
#define NTAG_REG_LAST_NDEF 1 // used as our status mailbox to the phone
#define NTAG_REG_NS 6
#define NS_RF_FIELD_PRESENT 0x01
#define NS_SRAM_I2C_READY 0x10
#define NS_I2C_LOCKED 0x40
#define NC_PTHRU_ON 0x40
#define NC_TRANSFER_DIR 0x01 // 1 = NFC -> I2C

// The last user block is reserved for firmware settings (main.c), so the
// NDEF text area ends before it.
#define NTAG_CFG_BLOCK 0x37
#define NTAG_CFG_BYTES 16

int16_t ntag_reg_read(uint8_t rega); // -1 on I2C error
bool ntag_reg_write(uint8_t rega, uint8_t mask, uint8_t value);
// Raw user-memory block access (block 0x01..0x37)
bool ntag_read_block(uint8_t block, __xdata uint8_t *buf16);
bool ntag_write_block(uint8_t block, __xdata const uint8_t *buf16);
// SRAM pass-through, direction NFC -> I2C (SRAM at NFC pages F0..FF)
bool ntag_passthrough(bool on);
// Read the 64-byte SRAM (I2C blocks F8..FB); releases it back to NFC
bool ntag_read_sram(__xdata uint8_t *buf64);

#endif
