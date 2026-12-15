#include "led.h"
#include "hal/hal.h"
#include "hal/time.h"
#include "pins.h"
#include <assert.h>

static_assert((LED_MAX & (LED_MAX - 1)) == 0, "LED_MAX must be a power of two");

static volatile uint8_t led_mask;   // requested colours, 0 = off
static volatile uint8_t led_level;  // 1..LED_MAX
static volatile uint8_t bus_locked; // the flash owns the shared pins
static volatile uint8_t pwm_phase;

static void pins_off(void)
{
    PIN_LED_BOOST = 0;
    PIN_LED_WHITE = 0;
    PIN_LED_RED = 0;
    PIN_LED_BLUE = 0;
    PIN_LED_GREEN = 0;
}

INTERRUPT(t4_isr, T4_VECTOR)
{
    T4OVFIF = 0;
    if (bus_locked)
        return;
    pwm_phase = (pwm_phase + 1) & (LED_MAX - 1);
    if (pwm_phase < led_level)
    {
        PIN_LED_RED = (led_mask & LED_RED) ? 1 : 0;
        PIN_LED_GREEN = (led_mask & LED_GREEN) ? 1 : 0;
        PIN_LED_BLUE = (led_mask & LED_BLUE) ? 1 : 0;
        PIN_LED_WHITE = (led_mask & LED_WHITE) ? 1 : 0;
        PIN_LED_BOOST = 1;
    }
    else
    {
        pins_off();
    }
}

void led_set(uint8_t mask, uint8_t level)
{
    if (!mask || !level)
    {
        led_off();
        return;
    }
    led_level = level > LED_MAX ? LED_MAX : level;
    led_mask = mask;
    if (!bus_locked)
    {
        // shared flash/RGB lines as GPIO; flash deselected and powered
        // so the LED lines don't back-feed it through its protection diodes
        P1SEL &= (uint8_t)~(PIN_FLASH_CS_MASK | PIN_FLASH_SCK_MASK | PIN_FLASH_MOSI_MASK |
                            PIN_FLASH_MISO_MASK);
        PIN_FLASH_CS = 1;
        P1DIR |= PIN_NFC_RAIL_MASK | PIN_FLASH_CS_MASK | PIN_FLASH_SCK_MASK |
                 PIN_FLASH_MOSI_MASK | PIN_FLASH_MISO_MASK;
        PIN_NFC_RAIL = 1;
    }
    P2SEL &= (uint8_t)~(PIN_LED_WHITE_MASK | PIN_LED_BOOST_MASK);
    P2DIR |= PIN_LED_WHITE_MASK | PIN_LED_BOOST_MASK;
    if (!(T4CTL & BIT(4)))
    {
        // 26 MHz / 128 / 51 = ~3.98 kHz
        // /128, OVF int, clear, modulo
        T4CC0 = 50;
        T4CTL = (uint8_t)((7 << 5) | BIT(3) | BIT(2) | 0x02);
        T4IE = 1;
        T4CTL |= BIT(4); // start
    }
}

void led_off(void)
{
    T4CTL &= ~BIT(4);
    T4IE = 0;
    led_mask = 0;
    pins_off();
}

void led_blink(uint8_t mask, uint8_t times, uint16_t on_ms, uint16_t off_ms)
{
    while (times--)
    {
        led_set(mask, LED_DIM);
        delay_ms(on_ms);
        led_off();
        delay_ms(off_ms);
    }
}

void led_bus_acquire(void)
{
    bus_locked = 1;
    pins_off();
}

void led_bus_release(void)
{
    // give the pins back to GPIO for the LEDs
    P1SEL &= (uint8_t)~(PIN_FLASH_SCK_MASK | PIN_FLASH_MOSI_MASK | PIN_FLASH_MISO_MASK);
    P1DIR |= PIN_FLASH_SCK_MASK | PIN_FLASH_MOSI_MASK | PIN_FLASH_MISO_MASK;
    pins_off();
    bus_locked = 0;
}
