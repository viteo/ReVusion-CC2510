#include "i2c.h"
#include "hal/hal.h"
#include "pins.h"

// Bit-banged I2C tuned for ~400 kHz (NTAG I2C plus supports Fast-mode:
// tLOW >= 1.3 us, tHIGH >= 0.6 us). CPU: 26 MHz, ~38 ns per cycle.
// Locals are forced into internal RAM (__data): with --model-large they
// would otherwise live in XDATA and every access costs several cycles.

#define SDA_LOW() (P0DIR |= PIN_I2C_SDA_MASK)
#define SDA_REL() (P0DIR &= (uint8_t)~PIN_I2C_SDA_MASK)
#define SCL_LOW() (P0DIR |= PIN_I2C_SCL_MASK)
#define SDA_IN() (PIN_I2C_SDA)
#define SCL_IN() (PIN_I2C_SCL)

// ~8 cycles = ~0.3 us
#define D() __asm__("nop\n nop\n nop\n nop\n nop\n nop\n nop\n nop")

// Release SCL and honour clock stretching (bounded wait)
static void scl_rel(void)
{
    __data uint8_t t = 0;
    P0DIR &= (uint8_t)~PIN_I2C_SCL_MASK;
    while (!SCL_IN() && --t)
    {
    }
    D();
    D();
}

void i2c_init(void)
{
    P0SEL &= (uint8_t)~(PIN_I2C_SDA_MASK | PIN_I2C_SCL_MASK);
    P0INP |= PIN_I2C_SDA_MASK | PIN_I2C_SCL_MASK; // no internal pull: board has external pull-ups
    PIN_I2C_SDA = 0;
    PIN_I2C_SCL = 0; // output latch low; pins are driven only via P0DIR
    SDA_REL();
    scl_rel();
}

void i2c_start(void)
{
    SDA_REL();
    scl_rel();
    SDA_LOW();
    D();
    D();
    SCL_LOW();
    D();
}

void i2c_stop(void)
{
    SDA_LOW();
    D();
    scl_rel();
    SDA_REL();
    D();
    D();
}

bool i2c_write(uint8_t b)
{
    __data uint8_t v = b;
    __data uint8_t i;
    __data bool ack;
    for (i = 8; i; i--)
    {
        if (v & 0x80)
            SDA_REL();
        else
            SDA_LOW();
        v <<= 1;
        D();
        D();
        scl_rel();
        SCL_LOW();
    }
    SDA_REL();
    D();
    D();
    scl_rel();
    ack = !SDA_IN();
    SCL_LOW();
    return ack;
}

uint8_t i2c_read(bool ack)
{
    __data uint8_t v = 0;
    __data uint8_t i;
    __data bool a = ack;
    SDA_REL();
    for (i = 8; i; i--)
    {
        D();
        D();
        scl_rel();
        v <<= 1;
        if (SDA_IN())
            v |= 1;
        SCL_LOW();
    }
    if (a)
        SDA_LOW();
    else
        SDA_REL();
    D();
    D();
    scl_rel();
    SCL_LOW();
    SDA_REL();
    return v;
}
