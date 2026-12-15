#include "power.h"
#include "hal/hal.h"
#include "hal/time.h"
#include "i2c.h"
#include "led.h"
#include "pins.h"

// TI CC2510 Errata Issue 1 ("Part May Hang in Power Mode"): DMA channel 0
// writes SLEEP = 0x04 (MODE = 00) at wake-up so SLEEP.MODE cannot latch
// non-zero and re-enter PM3.
static __xdata uint8_t pm3_buf[7] = {0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x04};
static __xdata uint8_t pm3_dma[8] = {0x00, 0x00, 0xDF, 0xBE, 0x00, 0x07, 0x20, 0x42};

// Port 1 interrupt: only used to wake from PM3. Clear the pin flag first,
// then the CPU flag. SLEEP.MODE must be cleared too: if the edge comes
// between setting MODE and PCON.IDLE, this makes the sleep code skip PM3
// instead of sleeping through the event (datasheet 12.1.3).
INTERRUPT(p1_isr, P1INT_VECTOR)
{
    P1IFG = 0;
    P1IF = 0;
    SLEEP &= ~0x03;
}

void power_nfc_flash_rail(bool on)
{
    P1DIR |= PIN_NFC_RAIL_MASK | PIN_FLASH_CS_MASK; // rail switch, flash CS
    P1DIR &= (uint8_t)~PIN_NFC_FD_MASK;              // FD input (external pull-up)
    if (on)
    {
        PIN_FLASH_CS = 1; // flash deselected
        if (!PIN_NFC_RAIL)
        {
            PIN_NFC_RAIL = 1;
            delay_ms(5); // NTAG power-up, flash tPUW
        }
        i2c_init();
    }
    else
    {
        P0DIR &= (uint8_t)~(PIN_I2C_SDA_MASK | PIN_I2C_SCL_MASK); // release SDA/SCL
        PIN_FLASH_CS = 0;
        PIN_NFC_RAIL = 0;
    }
}

static void park_pins(void)
{
    led_off(); // stops the PWM timer

    // Port 0: panel power off (P-FET gate high), panel lines low, I2C released
    // (pull-ups are unpowered), unused pins as inputs with pull-up.
    P0SEL = 0;
    P0 = PIN_EPD_POWER_MASK;
    P0DIR = PIN_EPD_POWER_MASK | PIN_EPD_CS_MASK | PIN_EPD_MOSI_MASK | PIN_EPD_SCK_MASK;
    P0INP = PIN_I2C_SDA_MASK | PIN_I2C_SCL_MASK;

    // Port 1: NFC/flash power off, FD input, panel DC/BUSY, flash CS/CLK/MOSI/
    // MISO driven low so nothing back-powers the unpowered panel / flash.
    P1SEL = 0;
    P1 = 0;
    P1DIR = (uint8_t)~PIN_NFC_FD_MASK;
    P1INP = PIN_NFC_FD_MASK;

    // Port 2: panel reset low, white LED and LED boost off.
    P2SEL = 0;
    P2 = 0;
    P2DIR |= PIN_EPD_RST_MASK | PIN_LED_WHITE_MASK | PIN_LED_BOOST_MASK;
}

void power_sleep_until_field(nfc_field_t state)
{
    bool level = (state == NFC_FIELD_GONE); // FD is active-low: 0 = present, 1 = gone
    park_pins();

    if (PIN_NFC_FD == level)
        return;

    // Disable non-wake interrupts (datasheet 12.1.3): Timer 3 ticks every 1 ms
    // and would otherwise fire during PM3 entry or wake the chip.
    T3IE = 0;
    T3CTL &= ~BIT(4);
    T3OVFIF = 0;
    T3IF = 0;
    T4OVFIF = 0;
    T4IF = 0;

    // Wake source: FD edge towards the wanted level
    if (level)
        PICTL &= ~BIT(1); // P1ICON = 0: rising edge
    else
        PICTL |= BIT(1); // falling edge
    P1IFG = 0;
    P1IF = 0;
    P1IEN = PIN_NFC_FD_MASK;
    IEN2 |= BIT(4); // P1IE
    irq_enable();

    // Run from the HS RC oscillator (13 MHz, max for HS RCOSC) while entering/leaving PM3
    SLEEP &= ~0x04; // power up both oscillators
    while (!(SLEEP & 0x20))
    { // HS RCOSC stable
    }
    CLKCON = 0x80 | 0x40 | 0x08 | 0x01; // 32k RC, HS RCOSC, tick 13 MHz, sys 13 MHz
    while (!(CLKCON & 0x40))
    {
    }
    SLEEP |= 0x04; // power down the crystal oscillator

    // Wait >130 us after switching CLKCON.OSC before entering PM3 (datasheet 12.1.5.3)
    // and align to a 32 kHz clock edge (Errata Issue 1).
    for (uint8_t k = 0; k < 6; k++)
    {
        uint8_t t = WORTIME0;
        while (WORTIME0 == t)
        {
        }
    }

    // The edge may have come while we were switching clocks: then the flag
    // is already set and we must not sleep.
    if (PIN_NFC_FD != level)
    {
        uint16_t buf_addr = (uint16_t)pm3_buf;
        uint16_t desc_addr = (uint16_t)pm3_dma;
        pm3_dma[0] = (uint8_t)(buf_addr >> 8);
        pm3_dma[1] = (uint8_t)buf_addr;
        DMAARM |= 0x81; // abort ch 0
        DMA0CFGH = (uint8_t)(desc_addr >> 8);
        DMA0CFGL = (uint8_t)desc_addr;
        DMAARM = 0x01; // arm ch 0

        MEMCTR |= 0x02; // disable flash cache per Errata Issue 1
        // datasheet sequence: set MODE, 3 NOPs, trigger DMA + enter PM3 if MODE survived
        SLEEP = (SLEEP & ~0x03) | 0x03; // PM3
        NOP();
        NOP();
        NOP();
        if (SLEEP & 0x03)
        {
            __asm__("mov 0xD7, #0x01\n" /* DMAREQ = 0x01 */
                    "nop\n"
                    "orl 0x87, #0x01\n" /* PCON |= 0x01 */
                    "nop");
        }
        MEMCTR &= ~0x02;
        DMAARM |= 0x81; // disarm ch 0 if PM3 was skipped
    }
    // ... wakes here after p1_isr

    P1IEN = 0;
    IEN2 &= ~BIT(4);
    clock_init(); // back to the 26 MHz crystal
    T3OVFIF = 0;
    T3IF = 0;
    T3CTL |= BIT(4);
    T3IE = 1;
}
