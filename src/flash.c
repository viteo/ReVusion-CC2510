#include "flash.h"
#include "board/led.h"
#include "board/pins.h"
#include "hal/hal.h"
#include "hal/time.h"

#define CS_LOW() (PIN_FLASH_CS = 0)
#define CS_HIGH() (PIN_FLASH_CS = 1)

static uint8_t spi(uint8_t b)
{
    URX1IF = 0;
    U1DBUF = b;
    while (!URX1IF)
    { // RX complete = full byte exchanged
    }
    return U1DBUF;
}

static void bus_take(void)
{
    led_bus_acquire();
    PERCFG |= BIT(1);    // USART1 at alternative 2 (P1_4..P1_7)
    U1CSR = 0x00;        // SPI master
    U1GCR = BIT(5) | 17; // mode 0, MSB first, BAUD_E 17
    U1BAUD = 0;          // 3.25 MHz (max SPI master rate = F/8)
    PIN_FLASH_CS = 1;
    P1DIR |= PIN_FLASH_CS_MASK | PIN_FLASH_SCK_MASK | PIN_FLASH_MOSI_MASK;
    P1DIR &= (uint8_t)~PIN_FLASH_MISO_MASK;
    P1SEL |= PIN_FLASH_SCK_MASK | PIN_FLASH_MOSI_MASK | PIN_FLASH_MISO_MASK;
}

static void bus_give(void)
{
    CS_HIGH();
    P1SEL &= (uint8_t)~(PIN_FLASH_SCK_MASK | PIN_FLASH_MOSI_MASK | PIN_FLASH_MISO_MASK);
    led_bus_release();
}

static void wait_ready(void)
{
    CS_LOW();
    spi(0x05); // read status register
    while (spi(0) & 0x01)
    { // BUSY
    }
    CS_HIGH();
}

uint32_t flash_jedec_id(void)
{
    uint32_t id;
    bus_take();
    CS_LOW();
    spi(0x9F);
    id = (uint32_t)spi(0) << 16;
    id |= (uint16_t)spi(0) << 8;
    id |= spi(0);
    bus_give();
    return id;
}

static void send_addr(uint8_t cmd, uint32_t addr)
{
    spi(cmd);
    spi((uint8_t)(addr >> 16));
    spi((uint8_t)(addr >> 8));
    spi((uint8_t)addr);
}

void flash_read(uint32_t addr, __xdata uint8_t *buf, uint16_t len)
{
    bus_take();
    CS_LOW();
    send_addr(0x03, addr);
    while (len--)
        *buf++ = spi(0);
    bus_give();
}

void flash_read_stride(uint32_t addr, uint16_t stride, __xdata uint8_t *buf, uint16_t n)
{
    bus_take();
    while (n--)
    {
        CS_LOW();
        send_addr(0x03, addr);
        *buf++ = spi(0);
        CS_HIGH();
        addr += stride;
    }
    bus_give();
}

void flash_write(uint32_t addr, __xdata const uint8_t *buf, uint16_t len)
{
    uint16_t n;
    bus_take();
    while (len)
    {
        n = FLASH_PAGE - (uint8_t)addr; // bytes left in this page
        if (n > len)
            n = len;
        CS_LOW();
        spi(0x06); // write enable
        CS_HIGH();
        CS_LOW();
        send_addr(0x02, addr); // page program
        addr += n;
        len -= n;
        while (n--)
            spi(*buf++);
        CS_HIGH();
        wait_ready(); // ~0.7..3 ms
    }
    bus_give();
}

void flash_erase_sector(uint32_t addr)
{
    uint8_t st;
    bus_take();
    CS_LOW();
    spi(0x06); // write enable
    CS_HIGH();
    CS_LOW();
    send_addr(0x20, addr); // sector erase
    CS_HIGH();
    bus_give(); // LEDs may shine while the chip erases internally
    do
    {
        delay_ms(5);
        bus_take();
        CS_LOW();
        spi(0x05); // read status register
        st = spi(0);
        bus_give();
    } while (st & 0x01); // BUSY
}
