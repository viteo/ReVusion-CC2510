#ifndef I2C_H
#define I2C_H

#include <stdbool.h>
#include <stdint.h>

// Bit-banged I2C master (CC2510 has no I2C peripheral).
// SDA/SCL: board/pins.h, open-drain emulated with P0DIR.
// External pull-ups are powered from the NFC/flash rail.
void i2c_init(void);
void i2c_start(void);
void i2c_stop(void);
bool i2c_write(uint8_t b); // returns true on ACK
uint8_t i2c_read(bool ack);

#endif
