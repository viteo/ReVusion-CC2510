#ifndef POWER_H
#define POWER_H

#include "hal/hal.h"
#include <stdbool.h>

INTERRUPT(p1_isr, P1INT_VECTOR); // board/power.c: wake-up from PM3 (visible to main())

// The NFC/flash power rail (PIN_NFC_RAIL, board/pins.h). It feeds the NTAG (NFC VCC), the I2C
// pull-ups and the SPI flash; all three are on or off together.
// On: rail up, flash deselected, 5 ms for both chips to start, I2C idle.
// Off: I2C and flash lines released/low first so nothing back-feeds the
// unpowered chips. power_sleep_until_field() always switches the rail off too.
void power_nfc_flash_rail(bool on);

typedef enum
{
    NFC_FIELD_PRESENT = 0,
    NFC_FIELD_GONE = 1,
} nfc_field_t;

// Put every peripheral line into its lowest-leakage state and sleep in PM3
// (all oscillators off, RAM retained) until the NTAG field-detect pin
// reaches the wanted field state (active-low: 0 = present, 1 = gone).
// Returns at once if already in that state. Returns with the 26 MHz
// crystal running and all peripherals unpowered (NFC/flash rail, panel,
// LEDs): the battery only feeds the sleeping CC2510 and the NTAG's field
// detector, which is powered by the phone's field.
void power_sleep_until_field(nfc_field_t state);

#endif
