#ifndef LED_H
#define LED_H

#include "hal/hal.h"
#include <stdint.h>

INTERRUPT(t4_isr, T4_VECTOR); // board/led.c: LED PWM (visible to main())

// Board LEDs, all powered from a boost converter enabled by PIN_LED_BOOST:
//   white LED : PIN_LED_WHITE
//   RGB LED   : red PIN_LED_RED, blue PIN_LED_BLUE, green PIN_LED_GREEN
//               (active high). The RGB pins are SHARED with the SPI flash
//               (pin map: board/pins.h).
// PIN_LED_WHITE/PIN_LED_BOOST are also the debug pins: the debugger resets
// the chip before using them, so driving them here is safe.
//
// Software PWM from the Timer 4 interrupt (~4 kHz, 16 levels at ~250 Hz).
// The timer only runs while an LED is lit. The SPI flash driver calls
// led_bus_acquire()/led_bus_release() around every access: meanwhile the
// LEDs are dark and the pins belong to the flash. Accesses are short, so a
// lit LED just looks continuously on.

#define LED_RED 0x01
#define LED_GREEN 0x02
#define LED_BLUE 0x04
#define LED_WHITE 0x08 // the separate white LED
#define LED_CYAN (LED_GREEN | LED_BLUE)

#define LED_MAX 16
#define LED_DIM 2 // default brightness: comfortable indoors

void led_set(uint8_t mask, uint8_t level); // level 0..LED_MAX (0 = off)
void led_off(void);
void led_blink(uint8_t mask, uint8_t times, uint16_t on_ms, uint16_t off_ms);

void led_bus_acquire(void); // flash driver: take the shared pins, LEDs dark
void led_bus_release(void);

#endif
