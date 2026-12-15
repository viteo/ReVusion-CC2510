// Minimal 2 KB resident bootloader for CC2510 tags (pages 0..1).
// Checks the OTA region at the top of SPI flash (src/flash_layout.h) for an
// OTA header ("G3FW"). If absent, immediately jumps to the main app at
// BOOT_APP_ADDR (0x0800).
// If present and CRC-16 (hardware RNDH/RNDL, poly 0x8005, init 0xFFFF) matches,
// copies the image from SPI flash into CC2510 pages 2..30, verifies, clears
// the SPI flash header, and boots the updated app.

#include "flash_layout.h"
#include "hal/hal.h"
#include "board/pins.h"
#include <assert.h>
#include <stdint.h>

#define PAGE_SIZE 1024U
#define SRAM_BUF_ADDR 0xF000U
#define SRAM_FN_ADDR 0xF400U

static __xdata __at(SRAM_BUF_ADDR)
uint8_t page_buf[PAGE_SIZE];
static __xdata __at(SRAM_FN_ADDR)
uint8_t sram_fn[48];

// Forward all CC2510 hardware interrupt vectors (0..17) to the app vector table.
#define VEC_FWD(n)                                                                                 \
    static void vec_##n(void) __interrupt(n) __naked                                               \
    {                                                                                              \
        (void)0;                                                                                   \
        __asm ljmp(BOOT_APP_ADDR + 3 + 8 * n) __endasm;                                            \
    }

VEC_FWD(0)  VEC_FWD(1)  VEC_FWD(2)  VEC_FWD(3)  VEC_FWD(4)  VEC_FWD(5)
VEC_FWD(6)  VEC_FWD(7)  VEC_FWD(8)  VEC_FWD(9)  VEC_FWD(10) VEC_FWD(11)
VEC_FWD(12) VEC_FWD(13) VEC_FWD(14) VEC_FWD(15) VEC_FWD(16) VEC_FWD(17)

// Erase page FADDRH and write 512 words (1024 bytes) from XDATA 0xF000.
// Executed from SRAM (0xF400) because CC2510 cannot read flash while writing.
static __code const uint8_t flash_page_routine[] = {
    0x75, 0xAE, 0x01, // MOV FCTL, #0x01   ; ERASE page
    0xE5, 0xAE,       // e: MOV A, FCTL
    0x20, 0xE7, 0xFB, //    JB ACC.7, e    ; wait BUSY
    0x90, 0xF0, 0x00, // MOV DPTR, #0xF000 ; page buffer
    0x7F, 0x02,       // MOV R7, #2        ; 512 words = 2 * 256
    0x7E, 0x00,       // MOV R6, #0
    0x75, 0xAE, 0x02, // MOV FCTL, #0x02   ; WRITE
    0xE0,             // w: MOVX A, @DPTR
    0xA3,             //    INC DPTR
    0xF5, 0xAF,       //    MOV FWDATA, A
    0xE0,             //    MOVX A, @DPTR
    0xA3,             //    INC DPTR
    0xF5, 0xAF,       //    MOV FWDATA, A
    0xE5, 0xAE,       // s: MOV A, FCTL
    0x20, 0xE6, 0xFB, //    JB ACC.6, s    ; wait SWBSY
    0xDE, 0xF1,       //    DJNZ R6, w
    0xDF, 0xEF,       //    DJNZ R7, w
    0xE5, 0xAE,       // b: MOV A, FCTL
    0x20, 0xE7, 0xFB, //    JB ACC.7, b    ; wait BUSY before returning to flash
    0x22              // RET
};
static_assert(sizeof(flash_page_routine) <= sizeof(sram_fn), "SRAM routine buffer too small");

static uint8_t spi(uint8_t b)
{
    URX1IF = 0;
    U1DBUF = b;
    while (!URX1IF)
    {
    }
    return U1DBUF;
}

static void spi_init(void)
{
    volatile uint16_t d;
    P1DIR |= PIN_NFC_RAIL_MASK | PIN_FLASH_CS_MASK; // rail, flash CS
    PIN_FLASH_CS = 1;
    if (!PIN_NFC_RAIL)
    {
        PIN_NFC_RAIL = 1;
        for (d = 0; d < 4000; d++)
        { // ~5 ms at 13 MHz RCOSC
        }
    }
    PERCFG |= BIT(1); // USART1 alt 2 (P1_4..P1_7)
    U1CSR = 0x00;
    U1GCR = BIT(5) | 17;
    U1BAUD = 0;
    P1DIR |= PIN_FLASH_SCK_MASK | PIN_FLASH_MOSI_MASK;
    P1DIR &= (uint8_t)~PIN_FLASH_MISO_MASK;
    P1SEL |= PIN_FLASH_SCK_MASK | PIN_FLASH_MOSI_MASK | PIN_FLASH_MISO_MASK;
}

static void spi_off(void)
{
    PIN_FLASH_CS = 1;
    P1SEL &= (uint8_t)~(PIN_FLASH_SCK_MASK | PIN_FLASH_MOSI_MASK | PIN_FLASH_MISO_MASK);
    PIN_FLASH_CS = 0;
    PIN_NFC_RAIL = 0;
}

static void spi_addr(uint8_t cmd, uint32_t addr)
{
    spi(cmd);
    spi((uint8_t)(addr >> 16));
    spi((uint8_t)(addr >> 8));
    spi((uint8_t)addr);
}

static void flash_read(uint32_t addr, __xdata uint8_t *buf, uint16_t len)
{
    PIN_FLASH_CS = 0;
    spi_addr(0x03, addr);
    while (len--)
        *buf++ = spi(0);
    PIN_FLASH_CS = 1;
}

static void flash_erase_sector0(void)
{
    uint8_t st;
    PIN_FLASH_CS = 0;
    spi(0x06); // WREN
    PIN_FLASH_CS = 1;
    PIN_FLASH_CS = 0;
    spi_addr(0x20, OTA_FLASH_BASE); // 4 KB sector erase
    PIN_FLASH_CS = 1;
    do
    {
        PIN_FLASH_CS = 0;
        spi(0x05); // RDSR
        st = spi(0);
        PIN_FLASH_CS = 1;
    } while (st & 0x01);
}

static uint16_t crc_spi_payload(uint16_t len)
{
    uint32_t addr = OTA_FLASH_BASE + OTA_DATA_OFFSET;
    uint16_t chunk, i;
    crc_reset();
    while (len)
    {
        chunk = len > PAGE_SIZE ? PAGE_SIZE : len;
        flash_read(addr, page_buf, chunk);
        for (i = 0; i < chunk; i++)
            crc_feed(page_buf[i]);
        addr += chunk;
        len -= chunk;
    }
    return crc_get();
}

static uint16_t crc_app_flash(uint16_t len)
{
    __code const uint8_t *p = (__code const uint8_t *)BOOT_APP_ADDR;
    uint16_t i;
    crc_reset();
    for (i = 0; i < len; i++)
        crc_feed(p[i]);
    return crc_get();
}

static void sleep_pm3(void)
{
    // Park all pins identically to board/power.c so nothing back-powers the panel,
    // NTAG or SPI flash, then enter PM3 (~0.3 uA) until reset/battery swap.
    P0SEL = 0;
    P0 = PIN_EPD_POWER_MASK; // panel P-FET off
    P0DIR = PIN_EPD_POWER_MASK | PIN_EPD_CS_MASK | PIN_EPD_MOSI_MASK | PIN_EPD_SCK_MASK;
    P0INP = PIN_I2C_SDA_MASK | PIN_I2C_SCL_MASK;

    P1SEL = 0;
    P1 = 0; // rail + flash CS + LED lines low
    P1DIR = (uint8_t)~PIN_NFC_FD_MASK;
    P1INP = PIN_NFC_FD_MASK;

    P2SEL = 0;
    P2 = 0;
    P2DIR |= PIN_EPD_RST_MASK | PIN_LED_WHITE_MASK | PIN_LED_BOOST_MASK;

    for (;;)
    {
        SLEEP = (SLEEP & ~0x03) | 0x03; // PM3
        NOP();
        NOP();
        NOP();
        if (SLEEP & 0x03)
        {
            PCON |= 0x01;
            NOP();
        }
    }
}

static void boot_app(void)
{
    spi_off();
    if (*(__code const uint8_t *)BOOT_APP_ADDR != 0xFF)
        ((void (*)(void))BOOT_APP_ADDR)();
    sleep_pm3();
}

void main(void)
{
    __xdata ota_hdr_t hdr;
    uint16_t off, chunk, i;
    uint8_t page, tries;

    EA = 0;
    spi_init();
    flash_read(OTA_FLASH_BASE, (__xdata uint8_t *)&hdr, sizeof(hdr));

    if (hdr.magic != OTA_MAGIC || hdr.length == 0 || hdr.length > BOOT_MAX_SIZE)
        boot_app();

    if (crc_spi_payload(hdr.length) != hdr.crc16)
    {
        flash_erase_sector0();
        boot_app();
    }

    for (i = 0; i < sizeof(flash_page_routine); i++)
        sram_fn[i] = flash_page_routine[i];

    for (tries = 0; tries < 3; tries++)
    {
        for (page = (uint8_t)(BOOT_APP_ADDR / PAGE_SIZE), off = 0; off < hdr.length;
             page++, off += PAGE_SIZE)
        {
            chunk = hdr.length - off;
            if (chunk > PAGE_SIZE)
                chunk = PAGE_SIZE;
            flash_read(OTA_FLASH_BASE + OTA_DATA_OFFSET + off, page_buf, chunk);
            for (i = chunk; i < PAGE_SIZE; i++)
                page_buf[i] = 0xFF;
            FADDRH = (uint8_t)(page << 1);
            FADDRL = 0;
            ((void (*)(void))SRAM_FN_ADDR)();
        }

        if (crc_app_flash(hdr.length) == hdr.crc16)
        {
            flash_erase_sector0();
            boot_app();
        }
    }

    // Keep "G3FW" in SPI flash and sleep in PM3 so a battery swap retries.
    spi_off();
    sleep_pm3();
}
