#ifndef PINS_H
#define PINS_H

// The tag's external pin map, in one place. Macros only: no code, no RAM.
//
// The *_MASK macros are the bits for the port direction/select/input
// registers (P0DIR, P1SEL, ...), which are not bit-addressable. The plain
// names are the bit-addressable port pins, for reads and writes.
//
// Both known boards (gl340-42-bwr, gu440-26-bwr) are wired the same; a board
// with a different routing gets its own block here, selected in board.h.

#include "hal/hal.h"

// ---- port 0 ----
#define PIN_EPD_POWER       P0_0 // panel power, active low (P-FET)
#define PIN_EPD_POWER_MASK  BIT(0)
#define PIN_EPD_CS          P0_1
#define PIN_EPD_CS_MASK     BIT(1)
#define PIN_EPD_MOSI        P0_3 // USART0 SPI alt. 1
#define PIN_EPD_MOSI_MASK   BIT(3)
#define PIN_I2C_SDA         P0_4 // NTAG I2C, open drain with external pull-up
#define PIN_I2C_SDA_MASK    BIT(4)
#define PIN_EPD_SCK         P0_5 // USART0 SPI alt. 1
#define PIN_EPD_SCK_MASK    BIT(5)
#define PIN_I2C_SCL         P0_6
#define PIN_I2C_SCL_MASK    BIT(6)

// ---- port 1 ----
#define PIN_NFC_RAIL       P1_0 // NTAG, I2C pull-ups and SPI flash power
#define PIN_NFC_RAIL_MASK  BIT(0)
#define PIN_NFC_FD         P1_1 // field detect, active low, wakes from PM3
#define PIN_NFC_FD_MASK    BIT(1)
#define PIN_EPD_DC         P1_2
#define PIN_EPD_DC_MASK    BIT(2)
#define PIN_EPD_BUSY       P1_3 // low = busy
#define PIN_EPD_BUSY_MASK  BIT(3)
#define PIN_FLASH_CS       P1_4 // USART1 SPI alt. 2
#define PIN_FLASH_CS_MASK  BIT(4)
#define PIN_FLASH_SCK      P1_5
#define PIN_FLASH_SCK_MASK BIT(5)
#define PIN_FLASH_MOSI     P1_6
#define PIN_FLASH_MOSI_MASK BIT(6)
#define PIN_FLASH_MISO     P1_7
#define PIN_FLASH_MISO_MASK BIT(7)

// ---- port 2 ----
#define PIN_EPD_RST        P2_0
#define PIN_EPD_RST_MASK   BIT(0)
#define PIN_LED_WHITE      P2_1 // also the debug data pin
#define PIN_LED_WHITE_MASK BIT(1)
#define PIN_LED_BOOST      P2_2 // LED boost converter, also debug clock
#define PIN_LED_BOOST_MASK BIT(2)

// The RGB LED shares P1_5..P1_7 with the flash SPI lines: the flash driver
// takes the pins over (led_bus_acquire), the LED driver uses them as GPIO.
#define PIN_LED_RED        PIN_FLASH_SCK
#define PIN_LED_RED_MASK   PIN_FLASH_SCK_MASK
#define PIN_LED_BLUE       PIN_FLASH_MOSI
#define PIN_LED_BLUE_MASK  PIN_FLASH_MOSI_MASK
#define PIN_LED_GREEN      PIN_FLASH_MISO
#define PIN_LED_GREEN_MASK PIN_FLASH_MISO_MASK

#endif
