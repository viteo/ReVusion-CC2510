#ifndef TIME_H
#define TIME_H

#include "hal.h"

INTERRUPT(timer3_isr, T3_VECTOR); // hal/time.c: millisecond tick (visible to main())

void clock_init(void); // run the system clock from the 26 MHz crystal (boot, after PM3)
void time_init(void); // Timer 3: 1 ms tick, 16-bit (wraps every 65.5 s; compare by subtraction)
uint16_t time_ms(void);
void delay_ms(uint16_t ms);

#endif
