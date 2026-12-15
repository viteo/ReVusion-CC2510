// LED demo: white LED, then all 7 RGB colours, then a "breathing" fade
// through the colours using the PWM brightness levels.

#include "board/led.h"
#include "hal/hal.h"
#include "hal/time.h"

static __code const uint8_t colours[] = {LED_RED,
                                         LED_RED | LED_GREEN,
                                         LED_GREEN,
                                         LED_GREEN | LED_BLUE,
                                         LED_BLUE,
                                         LED_RED | LED_BLUE,
                                         LED_RED | LED_GREEN | LED_BLUE};

void main(void)
{
    uint8_t i, l;

    clock_init();
    time_init();
    irq_enable();
    P0 = BIT(0); // panel power stays off
    P0DIR |= BIT(0);

    while (1)
    {
        led_blink(LED_WHITE, 3, 150, 150);
        delay_ms(500);

        for (i = 0; i < sizeof(colours); i++)
        {
            led_set(colours[i], LED_DIM);
            delay_ms(600);
        }
        led_off();
        delay_ms(500);

        for (i = 0; i < sizeof(colours); i++)
        {
            for (l = 1; l <= LED_MAX; l++)
            {
                led_set(colours[i], l);
                delay_ms(40);
            }
            for (l = LED_MAX; l > 0; l--)
            {
                led_set(colours[i], l);
                delay_ms(40);
            }
            led_off();
        }
        delay_ms(1000);
    }
}
