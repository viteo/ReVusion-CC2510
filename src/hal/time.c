#include "time.h"

static volatile uint16_t ticks;

void clock_init(void)
{
    SLEEP &= ~0x04; // power up both high-speed oscillators
    while (!(SLEEP & 0x40))
    { // XOSC_STB
    }
    CLKCON = 0x80; // 32 kHz RC osc, 26 MHz crystal, tick & system clock 26 MHz
    while (CLKCON & 0x40)
    { // wait until the switch has happened
    }
    NOP();
    SLEEP |= 0x04; // power down the unused HS RC oscillator
}

INTERRUPT(timer3_isr, T3_VECTOR)
{
    T3OVFIF = 0;
    ticks++;
}

void time_init(void)
{
    // 26 MHz / 128 = 203125 Hz; modulo mode counts 0..T3CC0 -> /203 = 1000.6 Hz
    T3CTL = (uint8_t)((7 << 5) | BIT(3) | BIT(1)); // /128, overflow int, modulo
    T3CC0 = 202;
    T3IE = 1;
    T3CTL |= BIT(4); // start
}

uint16_t time_ms(void)
{
    uint16_t v;
    bool state = irq_get();
    irq_disable();
    v = ticks;
    irq_restore(state);
    return v;
}

void delay_ms(uint16_t ms)
{
    uint16_t start = time_ms();
    while (time_ms() - start < ms)
    {
    }
}
