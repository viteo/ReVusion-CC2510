#ifndef FLASH_H
#define FLASH_H

#include "flash_layout.h"
#include <stdbool.h>
#include <stdint.h>

// Winbond W25X10 family (1 Mbit = 128 KB).
// USART1 SPI alt. 2 (pin map: board/pins.h).
// Powered by the NFC/flash rail: power_nfc_flash_rail() in board/power.h. Pins
// are shared with the RGB
// LED: every call takes the bus from the LED driver and gives it back.
// Busy waits are unbounded: a dead flash chip ends in a watchdog reset.

#define FLASH_SECTOR 0x1000UL // 4 KB erase unit
#define FLASH_PAGE 0x100      // 256 B program unit
// Manufacturer byte: W25X10 (EF 30 12), W25X10CL (EF 30 11).
#define FLASH_JEDEC_MFG_WINBOND 0xEFUL

uint32_t flash_jedec_id(void);
void flash_read(uint32_t addr, __xdata uint8_t *buf, uint16_t len);
// n single-byte reads at addr, addr+stride, ... in one bus session
void flash_read_stride(uint32_t addr, uint16_t stride, __xdata uint8_t *buf, uint16_t n);
// Program any length; split at page boundaries. Target must be erased.
void flash_write(uint32_t addr, __xdata const uint8_t *buf, uint16_t len);
void flash_erase_sector(uint32_t addr); // ~30..300 ms, blocks

#endif
