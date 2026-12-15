// Driver for the Pervasive Displays UC81xx-style BWR panels used by the
// Vusion tags. One command sequence shared by every board; the few panel
// differences (PSR value, refresh command, reset timing, black-plane
// polarity, busy settle) are selected at compile time from the board profile
// in src/board/board.h. They are #ifs, not a runtime table: on this 8051
// every byte of flash counts, and a table lookup costs more than the code it
// saves.
//
// Sequence follows Pervasive Displays' PDLS_EXT3_Basic_Global library.
// BUSY: low = busy.
//
// Pin map: board/pins.h (panel power, CS, MOSI, SCK, DC, BUSY, RESET).

#include "board/board.h"
#include "board/pins.h"
#include "diag.h"
#include "epd.h"
#include "hal/hal.h"
#include "hal/time.h"

#define BUSY_TIMEOUT_MS 30000

__xdata uint8_t epd_row_buf[EPD_BUF_BYTES];
uint8_t epd_cur_plane;
uint16_t epd_cur_row;

static void spi_init(void)
{
    PERCFG &= ~0x01;          // USART0 at alternative 1 (P0_2..P0_5)
    U0CSR = 0x00;             // SPI mode, master
    U0GCR = BIT(5) | 17;      // CPOL=0, CPHA=0, MSB first, BAUD_E=17
    U0BAUD = 0;               // BAUD_M=0 -> 26 MHz*256*2^17/2^28 = 3.25 MHz
    P0SEL |= PIN_EPD_MOSI_MASK | PIN_EPD_SCK_MASK; // only MOSI and SCK as peripheral
}

static void spi_byte(uint8_t b)
{
    UTX0IF = 0;
    U0DBUF = b;
    // UTX0IF only means "buffer free"; also wait until the byte has fully
    // left the shift register (U0CSR.ACTIVE), otherwise toggling CS/DC right
    // after this call cuts off the last bits and the panel drops the command.
    while (!UTX0IF)
    {
    }
    while (U0CSR & 0x01)
    {
    }
}

static void gpio_active(void)
{
    // outputs: power, CS, MOSI/SCK, DC, RESET
    PIN_EPD_CS = 1;
    PIN_EPD_DC = 1;
    PIN_EPD_RST = 1;
    P0DIR |= PIN_EPD_POWER_MASK | PIN_EPD_CS_MASK | PIN_EPD_MOSI_MASK | PIN_EPD_SCK_MASK;
    P1DIR |= PIN_EPD_DC_MASK;
    P1DIR &= (uint8_t)~PIN_EPD_BUSY_MASK; // BUSY input
    P2DIR |= PIN_EPD_RST_MASK;
}

static void gpio_off(void)
{
    // Drive all panel lines low so nothing back-powers the unpowered panel
    P0SEL &= (uint8_t)~(PIN_EPD_MOSI_MASK | PIN_EPD_SCK_MASK);
    PIN_EPD_MOSI = 0;
    PIN_EPD_SCK = 0;
    PIN_EPD_CS = 0;
    PIN_EPD_DC = 0;
    PIN_EPD_RST = 0;
    PIN_EPD_POWER = 1; // P-FET off
}

static void cmd(uint8_t c)
{
    PIN_EPD_DC = 0;
    PIN_EPD_CS = 0;
    spi_byte(c);
    PIN_EPD_CS = 1;
    PIN_EPD_DC = 1;
}

static void cmd_data1(uint8_t c, uint8_t d)
{
    PIN_EPD_DC = 0;
    PIN_EPD_CS = 0;
    spi_byte(c);
    PIN_EPD_DC = 1;
    spi_byte(d);
    PIN_EPD_CS = 1;
}

static void cmd_data2(uint8_t c, uint8_t d0, uint8_t d1)
{
    PIN_EPD_DC = 0;
    PIN_EPD_CS = 0;
    spi_byte(c);
    PIN_EPD_DC = 1;
    spi_byte(d0);
    spi_byte(d1);
    PIN_EPD_CS = 1;
}

// The panel pulls BUSY low a little *after* a command (measured live:
// power-on ~80 ms, refresh ~17.8 s, power-off ~20 ms), so first give it up
// to 50 ms to go low, then wait for it to return high. Some panels need a
// settle time after BUSY rises before accepting the next command.
// Returns 0 when ready, 1 on timeout. Records the total duration in
// diag.busy_ms[slot] (see diag.h).
static uint8_t wait_busy(uint8_t slot)
{
    uint16_t start = time_ms();
    uint16_t elapsed;
    while (PIN_EPD_BUSY == 1 && time_ms() - start < 50)
    {
    }
    while (PIN_EPD_BUSY == 0)
    {
        wdt_feed();
        if (time_ms() - start > BUSY_TIMEOUT_MS)
        {
            diag.busy_ms[slot] = 0xFFFF;
            return 1;
        }
    }
#if BOARD_EPD_BUSY_SETTLE_MS
    delay_ms(BOARD_EPD_BUSY_SETTLE_MS);
#endif
    elapsed = time_ms() - start;
    diag.busy_ms[slot] = elapsed > 0xFFFE ? 0xFFFE : (uint16_t)elapsed;
    return 0;
}

static void send_plane(uint8_t index, uint8_t plane, epd_row_fn source)
{
    uint8_t col;
    PIN_EPD_DC = 0;
    PIN_EPD_CS = 0;
    spi_byte(index);
    PIN_EPD_DC = 1;
    epd_cur_plane = plane;
    for (epd_cur_row = 0; epd_cur_row < EPD_HEIGHT; epd_cur_row++)
    {
        wdt_feed();
        source();
        // Some panels invert the black plane: 0 = black, 1 = white. The API
        // is always 1 = black, so invert here when the board asks for it.
        // Red plane: 1 = red everywhere.
#if BOARD_EPD_INVERT_BLACK
        if (plane == 0)
        {
            for (col = 0; col < EPD_ROW_BYTES; col++)
                spi_byte(~epd_row_buf[col]);
            continue;
        }
#endif
        for (col = 0; col < EPD_ROW_BYTES; col++)
            spi_byte(epd_row_buf[col]);
    }
    PIN_EPD_CS = 1;
}

static uint8_t fail(uint8_t stage)
{
    diag.error = stage;
    gpio_off();
    return stage;
}

uint8_t epd_update(epd_row_fn source, uint8_t temperature_c)
{
    diag.error = 0;

    diag.stage = 1; // power on panel
    gpio_active();
    spi_init();
    PIN_EPD_POWER = 0;
    delay_ms(50);

    diag.stage = 2; // hardware reset
    PIN_EPD_RST = 1;
#if BOARD_EPD_EXTRA_RESET
    delay_ms(1);
    PIN_EPD_RST = 0;
    delay_ms(5);
    PIN_EPD_RST = 1;
    delay_ms(10);
    PIN_EPD_RST = 0;
    delay_ms(5);
    PIN_EPD_RST = 1;
    delay_ms(1);
#else
    delay_ms(5);
    PIN_EPD_RST = 0;
    delay_ms(10);
    PIN_EPD_RST = 1;
    delay_ms(5);
#endif
    PIN_EPD_CS = 1;
#if BOARD_EPD_POST_RESET_MS
    delay_ms(BOARD_EPD_POST_RESET_MS);
#endif
#if BOARD_EPD_BUSY_AFTER_RESET
    if (wait_busy(BUSY_BEFORE_ON))
        return fail(2);
#endif
    diag.busy_idle = PIN_EPD_BUSY;

    diag.stage = 3;        // initial settings
    cmd_data1(0x00, 0x0E); // soft reset
#if BOARD_EPD_BUSY_AFTER_SOFT_RESET
    if (wait_busy(BUSY_BEFORE_ON))
        return fail(3);
#else
    delay_ms(5);
#endif
    cmd_data1(0xE5, temperature_c); // input temperature
    cmd_data1(0xE0, 0x02);          // active temperature
    cmd_data2(0x00, BOARD_EPD_PSR0, BOARD_EPD_PSR1);

    diag.stage = 4; // image data
    send_plane(0x10, 0, source);
    send_plane(0x13, 1, source);

    diag.stage = 5; // DC/DC power on
    if (wait_busy(BUSY_BEFORE_ON))
        return fail(5);
#if BOARD_EPD_POWER_ON_USE_DATA
    cmd_data1(0x04, 0x00);
#else
    cmd(0x04);
#endif
    if (wait_busy(BUSY_POWER_ON))
        return fail(5);

    diag.stage = 6; // refresh
#if BOARD_EPD_REFRESH_USE_DATA
    cmd_data1(BOARD_EPD_REFRESH_CMD, 0x00);
#else
    cmd(BOARD_EPD_REFRESH_CMD);
#endif
    delay_ms(5);
    if (wait_busy(BUSY_REFRESH))
        return fail(6);

    diag.stage = 7; // DC/DC power off
    cmd(0x02);
    if (wait_busy(BUSY_POWER_OFF))
        return fail(7);

    gpio_off();
    diag.stage = 8; // done
    diag.runs++;
    return 0;
}
