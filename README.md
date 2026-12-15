# ReVusion

Open firmware for **Vusion** e-paper shelf labels built around the TI CC2510F32 (8051, 32 KB flash, 4 KB RAM), an NXP NT3H2111 NFC tag.

Supported tags (the board ID is the name printed on the tag, shortened):

| Board ID       | Tag                  | Panel                                               |
|----------------|----------------------|-----------------------------------------------------|
| `gl340-42-bwr` | VUSION 4.2 BWR GL340 | Pervasive Displays 4.17" 400×300 BWR (`VE2417ES054`) |
| `gu440-26-bwr` | VUSION 2.6 BWR GU440 | Pervasive Displays 2.66" 152×296 BWR (`SE2266FS093`) |

The label is updated with a phone over NFC. Standard NFC apps can write text notes (NDEF Text); images and OTA firmware updates use the custom 64-byte frame protocol in [PROTOCOL.md](PROTOCOL.md), with `tools/img2payload.py` as the reference encoder. Between updates the CC2510 sleeps in PM3 with the NFC tag, flash and panel unpowered; the NFC field wakes it.

Text notes are word-wrapped and set in the largest size that fits the screen, with optional `#title`, `!red` and `-list` markup. A single space redraws the help screen; a single `%` draws a procedural artistic pattern.

## Building

Requires [SDCC](https://sdcc.sourceforge.net/) 4.x and GNU make in `PATH` (on Windows, Git Bash or MSYS2), Python 3 with `pyserial` for flashing, and `Pillow` for `tools/img2payload.py`.

```
make BOARD=gl340-42-bwr                          # build/firmware-gl340-42-bwr.hex
make BOARD=gl340-42-bwr flash PORT=/dev/ttyACM0  # write, verify, run
make BOARD=gl340-42-bwr erase PORT=/dev/ttyACM0  # chip erase + NTAG unlock
make BOARD=gl340-42-bwr diag  PORT=/dev/ttyACM0  # read the diagnostic record
```

A board ID is `<model>-<size>-<colour>` (`BOARD=gl340-42-bwr`). Rotation can be changed at runtime with an NFC text note `@0|90|180|270`.

## Flashing a tag

A fresh tag tends to have the CC2510 debug interface and the NTAG write protection locked, so it needs one unlock before it accepts firmware. The debugger is a CCLib-compatible proxy wired to the tag's debug pads and to the PC over USB; it appears as a serial port, passed as `PORT`.

```
make erase PORT=/dev/ttyACM0                    # MCU chip erase + NTAG unlock
make BOARD=gl340-42-bwr flash PORT=/dev/ttyACM0 # write bootloader + app, and run
```

`erase` clears the CC2510 debug lock with a chip erase and then unlocks the NTAG over I2C (`make ntag-unlock` does only the NTAG part), so follow it with a flash. `flash` writes the merged image - the resident bootloader at `0x0000` and the app from `0x0800` - and starts it. After this first write, app updates can be delivered over the air via NFC ([PROTOCOL.md](PROTOCOL.md)).

The debug pads sit on the PCB edge, five per side. Hold the tag with the component side towards you and the pad edge at the top; the pads read left to right as:

```
       VCC  RST   -   CLK  GND      front (component side)
   ═══════════════════════════════   PCB edge
        -    -    -   DAT   -       back (flat side)
```

`VCC` is 3.3V from the proxy, `RST` is reset, `CLK` the debug clock (`P2_2`), `DAT` the debug data (`P2_1`) and `GND` is ground. The back row is listed in the same direction as the front; `CLK` and `DAT` are opposite each other, the other pads are unused.

## How it works

The CC2510 flash holds two programs: a 2 KB bootloader at `0x0000` and the app at `0x0800`. On every reset the bootloader checks the OTA staging area at the top of the SPI flash; a valid image (header `G3FW`, CRC-16) is copied over the app, verified, and the header cleared. Without one it jumps straight to the app.

The app idles in PM3 with the NTAG, flash and panel unpowered. The NFC field wakes it through the NTAG field-detect pin, it powers the NTAG and serves the phone over its SRAM pass-through: text notes are decoded and drawn, images go to the wear-levelled ring in the SPI flash and are drawn at once, and firmware updates are staged in the OTA area for the bootloader to apply on the next reboot. A `%` text command hands the screen to art module: one of five procedural patterns - kaleidoscope, Julia/Mandelbrot, Truchet tiles, noise contours/marble, Fresnel moiré - reseeded on every tap from ADC thermal noise, so no two generated images match.

Drawing is frame-bufferless: `gfx` lays out a display list, `rotate` maps it into panel scan order, and `epd` streams it out. `board/` holds the pin map and panel profile per tag, `hal/` the CC2510 clock, timer, watchdog and IRQ, and `diag.h` a retained record in SRAM that `tools/cc2510_flash.py` reads back over the debugger.

## Acknowledgements

- [imagotag-hack](https://github.com/andrei-tatar/imagotag-hack): pinouts and tag capabilities
- [CCLib](https://github.com/wavesoft/CCLib): CC debug interface protocol
- [PDLS_EXT3_Basic_Global](https://github.com/rei-vilo/PDLS_EXT3_Basic_Global): panel init sequence

## License

Released into the public domain under [The Unlicense](UNLICENSE). The text font is derived from Newstroke, the stroke font Vladimir Uryvaev made for KiCad (CC0 1.0).
