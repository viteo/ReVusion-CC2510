#ifndef HAL_H
#define HAL_H

#include <cc2510fx.h>
#include <stdbool.h>
#include <stdint.h>

#define BIT(x) (1 << (x))

// Watchdog: ~1 s timeout (32768 periods of the 32 kHz RC oscillator).
// It is stopped and reset in PM2/PM3, so it only guards the awake time.
// Long-running loops call wdt_feed().
#define WDT_INT_1S 0x00
#define wdt_start() (WDCTL = BIT(3) | WDT_INT_1S)
#define wdt_feed()                             \
    do                                         \
    {                                          \
        WDCTL = 0xA0 | BIT(3) | WDT_INT_1S;    \
        WDCTL = 0x50 | BIT(3) | WDT_INT_1S;    \
    } while (0)

// SLEEP.RST: cause of the last reset
#define RESET_CAUSE() ((SLEEP >> 3) & 0x03)
#define RESET_POR 0
#define RESET_EXT 1
#define RESET_WDT 2

// Global interrupts (EA bit)
#define irq_enable() (EA = 1)
#define irq_disable() (EA = 0)
#define irq_get() (EA)
#define irq_restore(s) (EA = (s))

// CC2510 hardware CRC-16 (RNDH/RNDL): poly 0x8005, init 0xFFFF, MSB-first,
// no reflection, no final XOR. Reset, feed every byte, then read the result.
#define crc_reset() (RNDL = 0xFF, RNDL = 0xFF)
#define crc_feed(b) (RNDH = (b))
#define crc_get() (((uint16_t)RNDH << 8) | RNDL)

#endif
