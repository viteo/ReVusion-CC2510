#ifndef DIAG_H
#define DIAG_H

#include <stdint.h>

// Retained diagnostics record at a fixed SRAM address, outside the linker's XRAM area
// (the Makefile limits XRAM to 0xF000-0xFCFF) so the C startup code never
// touches it. Must stay below 0xFDA2: 0xFDA2-0xFEFF is NOT retained in
// PM2/PM3 (CC2510 datasheet 10.2.2). SRAM survives resets, including the
// one caused by entering debug mode, so the PC tool can read it back:
//   make diag   (python tools/cc2510_flash.py -p COMx diag)
// Keep in sync with cmd_diag() in tools/cc2510_flash.py.
#define DIAG_ADDR 0xFD00
#define DIAG_MAGIC 0xD6 // change when the layout changes

// diag.busy_ms[] slots: BUSY wait durations of the last display update
#define BUSY_POWER_ON 0
#define BUSY_REFRESH 1
#define BUSY_POWER_OFF 2
#define BUSY_BEFORE_ON 3 // before the power-on command

typedef struct
{
    uint8_t magic;         // DIAG_MAGIC when valid
    uint8_t stage;         // last display update stage reached (see epd.c)
    uint8_t error;         // 0 = ok, else stage that timed out
    uint8_t busy_idle;     // BUSY level right after reset (1 = ready)
    uint16_t busy_ms[4];   // ms, 0xFFFF = timeout
    uint16_t runs;         // display updates done
    uint16_t wakes;        // wake-ups from PM3 (phone taps)
    uint32_t dbg[3];       // last image transfer, see xfer.c (hwtest: free)
    uint8_t wdt_resets;    // watchdog resets since the record was created
    uint8_t version;       // FW_VERSION_NUM of the firmware that wrote it
    uint8_t idle_timeouts; // sessions ended by the 30 s idle timeout (xfer.h)
} diag_t;

static __xdata __at(DIAG_ADDR) volatile diag_t diag;

#endif
