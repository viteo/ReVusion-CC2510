#!/usr/bin/env python3
"""Draw a text note with the fonttest app (hwtest/fonttest.c), without NFC.

  make BOARD=<board> hwtest
  make BOARD=<board> flash FILE=build/fonttest-<board>.hex PORT=/dev/ttyACM0
  python3 tools/fonttest.py -p /dev/ttyACM0 note.txt [--wait 30]

The UTF-8 text is converted to the firmware character set like
src/font.c does it, written to SRAM at 0xFD40 over the debugger, and
the chip is reset to draw it. With --wait the tool waits that many
seconds, then reads back whether the update finished.
"""
import argparse
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import cc2510_flash as cf  # noqa: E402
from gen_fonts import EXTRA  # noqa: E402

MAGIC = 0x7E
TEXT_MAX = 500
MAP = {0xA0: " ", 0x2018: "'", 0x2019: "'", 0x201C: '"', 0x201D: '"', 0x201E: '"',
       0x2010: "-", 0x2011: "-", 0x2022: "*", 0x2026: "...", 0x09: " "}


def encode(text):
    out = bytearray()
    for ch in text:
        cp = ord(ch)
        if cp == 0x0D:
            continue
        if cp == 0x0A or 0x20 <= cp < 0x7F:
            out.append(cp)
        elif cp in EXTRA:
            out.append(0x80 + EXTRA.index(cp))
        elif cp in MAP:
            out += MAP[cp].encode()
        else:
            out.append(0x7F)
    return bytes(out[:TEXT_MAX])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-p", "--port", required=True)
    ap.add_argument("file")
    ap.add_argument("--wait", type=int, default=0, help="seconds, then check the result")
    a = ap.parse_args()
    data = bytes([MAGIC]) + encode(open(a.file, encoding="utf-8").read()) + b"\0"
    dbg = cf.open_dbg(a.port)
    dbg.halt()
    cf.write_xdata(dbg, 0xFD40, data)
    if bytes(cf.read_xdata(dbg, 0xFD40, len(data))) != data:
        sys.exit("SRAM write verify failed")
    dbg.sendFrame(cf.CMD_RESET)
    dbg.ser.close()
    print("drawing %d bytes" % (len(data) - 2))
    if a.wait:
        time.sleep(a.wait)
        dbg = cf.open_dbg(a.port)  # halts the chip: only once it is done
        d = cf.read_xdata(dbg, 0xFD00, 28)
        u32 = lambda i: int.from_bytes(d[i:i + 4], "little")
        print("done" if d[16] == 1 else "NOT done", "error stage:", d[2],
              "refresh ms:", d[6] | d[7] << 8, "layout ms:", u32(20),
              "rasterise ms:", u32(24))
        dbg.sendFrame(cf.CMD_RESET)  # mailbox is cleared: it only blinks
        dbg.ser.close()


if __name__ == "__main__":
    main()
