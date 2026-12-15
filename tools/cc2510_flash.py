#!/usr/bin/env python3
"""
CC2510 flash tool over a CCLib-compatible debug proxy (STM32 / Pico / Arduino).

CCLib's generic writeCODE() targets CC253x/CC254x (XDATA-mapped flash
registers, BURST_WRITE, DMA triggers) and does not work on CC251x.
This tool only uses DEBUG_INSTR / HALT / RESUME / READ_STATUS, following
TI SWRA124 ("CC1110/CC2430/CC2510 Debug and Programming Interface"):

  1. copy one 1 KB page of data into SRAM at 0xF000 (via MOVX)
  2. copy a tiny erase+write routine into SRAM after it
  3. LJMP to the routine via DEBUG_INSTR, RESUME
  4. the routine ends with 0xA5 (debug breakpoint) -> CPU halts
  5. read back via MOVC and compare

Usage:
  python cc2510_flash.py -p COM44 info
  python cc2510_flash.py -p COM44 erase            (chip erase, clears debug lock)
  python cc2510_flash.py -p COM44 ntag-unlock      (clear NTAG RF write protection via I2C)
  python cc2510_flash.py -p COM44 write fw.hex     (page-erase + write + verify)
  python cc2510_flash.py -p COM44 read out.bin     (only works when unlocked)
  python cc2510_flash.py -p COM44 run              (start program from 0x0000)
"""
import argparse
import sys
import time

import serial

CMD_ENTER = 0x01
CMD_EXIT = 0x02
CMD_CHIP_ID = 0x03
CMD_STATUS = 0x04
CMD_PC = 0x05
CMD_EXEC_1 = 0x07
CMD_EXEC_2 = 0x08
CMD_EXEC_3 = 0x09
CMD_CHPERASE = 0x0D
CMD_RESUME = 0x0E
CMD_HALT = 0x0F
CMD_RESET = 0x10      # plain reset -> run firmware (optional proxy extension)
CMD_PING = 0xF0
CMD_INSTR_VER = 0xF1
CMD_INSTR_UPD = 0xF2

ANS_OK = 0x01
ANS_ERROR = 0x02
ANS_READY = 0x03

# CC251x debug instruction table (CCLib protocol v2)
CC2510_INSTR_VER = 2
CC2510_INSTR_TABLE = bytes([
    CC2510_INSTR_VER,
    0x44,  # I_HALT
    0x4C,  # I_RESUME
    0x24,  # I_RD_CONFIG
    0x1D,  # I_WR_CONFIG
    0x55,  # I_DEBUG_INSTR_1
    0x56,  # I_DEBUG_INSTR_2
    0x57,  # I_DEBUG_INSTR_3
    0x68,  # I_GET_CHIP_ID
    0x28,  # I_GET_PC
    0x34,  # I_READ_STATUS
    0x5C,  # I_STEP_INSTR
    0x14,  # I_CHIP_ERASE
    0x00, 0x00, 0x00,
])

FLASH_SIZE = 32 * 1024
PAGE_SIZE = 1024
WORD_SIZE = 2
RAM_BUF = 0xF000                 # page data buffer in SRAM
RAM_ROUTINE = RAM_BUF + PAGE_SIZE  # flash routine right after it

ST_ERASE_DONE = 0x80
ST_CPU_HALTED = 0x20
ST_DEBUG_LOCKED = 0x04


class CCProxy:
    """Minimal client for the 4-byte CCLib_proxy serial protocol."""

    def __init__(self, port):
        self.port = port
        try:
            self.ser = serial.Serial(port, baudrate=9600, timeout=0.25, write_timeout=3.0)
        except serial.SerialException as e:
            raise IOError("Could not open port %s: %s" % (port, e))

        # Native USB-CDC proxies respond immediately; classic DTR-reset Arduinos
        # need a couple of seconds for their bootloader to finish.
        try:
            self.sendFrame(CMD_PING)
        except IOError:
            time.sleep(2.5)
            self.ser.reset_input_buffer()
            try:
                self.sendFrame(CMD_PING)
            except IOError as e:
                self.ser.close()
                raise IOError("No CCLib proxy responding on %s (%s)" % (port, e))

        self.ser.timeout = 3.0
        self.enter()
        self.chipID = self.sendFrame(CMD_CHIP_ID)

    def close(self):
        if self.ser and self.ser.is_open:
            self.ser.close()

    def readFrame(self):
        frame = self.ser.read(3)
        if len(frame) < 3:
            raise IOError("Timed out reading from proxy on %s" % self.port)
        status, hi, lo = frame[0], frame[1], frame[2]
        if status == ANS_ERROR:
            msgs = {
                1: "debugger not initialized",
                2: "target not in debug mode",
                3: "target not responding (check wiring)",
                4: "proxy serial timeout",
                0xFF: "unsupported command",
            }
            raise IOError("Proxy error 0x%02X (%s)" % (lo, msgs.get(lo, "unknown")))
        if status == ANS_READY:
            return ANS_READY
        if status != ANS_OK:
            raise IOError("Unknown proxy status 0x%02X" % status)
        return (hi << 8) | lo

    def sendFrame(self, cmd, c1=0, c2=0, c3=0):
        self.ser.write(bytes([cmd & 0xFF, c1 & 0xFF, c2 & 0xFF, c3 & 0xFF]))
        self.ser.flush()
        return self.readFrame()

    def enter(self):
        return self.sendFrame(CMD_ENTER)

    def halt(self):
        return self.sendFrame(CMD_HALT)

    def resume(self):
        return self.sendFrame(CMD_RESUME)

    def getStatus(self):
        return self.sendFrame(CMD_STATUS)

    def getPC(self):
        return self.sendFrame(CMD_PC)

    def instr(self, c1, c2=None, c3=None):
        if c2 is None:
            return self.sendFrame(CMD_EXEC_1, c1)
        if c3 is None:
            return self.sendFrame(CMD_EXEC_2, c1, c2)
        return self.sendFrame(CMD_EXEC_3, c1, c2, c3)

    def instri(self, c1, i1):
        return self.sendFrame(CMD_EXEC_3, c1, (i1 >> 8) & 0xFF, i1 & 0xFF)

    def update_instr_table(self, table):
        assert len(table) == 16
        if self.sendFrame(CMD_INSTR_UPD) != ANS_READY:
            raise IOError("Proxy refused instruction table update")
        self.ser.write(table)
        self.ser.flush()
        ver = self.readFrame()
        if ver != table[0]:
            raise IOError("Instruction table update failed (got v%d, expected v%d)"
                          % (ver, table[0]))


def status_str(s):
    names = [(0x80, "CHIP_ERASE_DONE"), (0x40, "PCON_IDLE"), (0x20, "CPU_HALTED"),
             (0x10, "POWER_MODE_0"), (0x08, "HALT_STATUS"), (0x04, "DEBUG_LOCKED"),
             (0x02, "OSC_STABLE"), (0x01, "STACK_OVERFLOW")]
    return "0x%02X [%s]" % (s, " ".join(n for b, n in names if s & b))


def open_dbg(port):
    dbg = CCProxy(port)
    if (dbg.chipID & 0xFF00) != 0x8100:
        dbg.close()
        sys.exit("Not a CC2510 (chip ID 0x%04X)" % dbg.chipID)
    if dbg.sendFrame(CMD_INSTR_VER) != CC2510_INSTR_VER:
        dbg.update_instr_table(CC2510_INSTR_TABLE)
    return dbg


def read_code(dbg, addr, size):
    dbg.instri(0x90, addr)               # MOV DPTR,#addr
    out = bytearray()
    for _ in range(size):
        dbg.instr(0xE4)                  # CLR A
        out.append(dbg.instr(0x93) & 0xFF)  # MOVC A,@A+DPTR
        dbg.instr(0xA3)                  # INC DPTR
    return out


def write_xdata(dbg, addr, data):
    dbg.instri(0x90, addr)               # MOV DPTR,#addr
    for b in data:
        dbg.instr(0x74, b)               # MOV A,#b
        dbg.instr(0xF0)                  # MOVX @DPTR,A
        dbg.instr(0xA3)                  # INC DPTR


def flash_routine(page):
    words = PAGE_SIZE // WORD_SIZE       # 512
    faddrh = (page * PAGE_SIZE // WORD_SIZE) >> 8  # word address high byte
    return bytes([
        0x75, 0xAD, faddrh,              # MOV FADDRH,#page
        0x75, 0xAC, 0x00,                # MOV FADDRL,#0
        0x75, 0xAE, 0x01,                # MOV FCTL,#01   ; ERASE page
        0xE5, 0xAE,                      # e: MOV A,FCTL
        0x20, 0xE7, 0xFB,                #    JB ACC.7,e  ; wait BUSY
        0x90, RAM_BUF >> 8, RAM_BUF & 0xFF,  # MOV DPTR,#buf
        0x7F, (words >> 8) & 0xFF,       # MOV R7,#hi
        0x7E, words & 0xFF,              # MOV R6,#lo
        0x75, 0xAE, 0x02,                # MOV FCTL,#02   ; WRITE
        0x7D, WORD_SIZE,                 # w: MOV R5,#2
        0xE0,                            # b: MOVX A,@DPTR
        0xA3,                            #    INC DPTR
        0xF5, 0xAF,                      #    MOV FWDATA,A
        0xDD, 0xFA,                      #    DJNZ R5,b
        0xE5, 0xAE,                      # s: MOV A,FCTL
        0x20, 0xE6, 0xFB,                #    JB ACC.6,s  ; wait SWBSY
        0xDE, 0xF1,                      #    DJNZ R6,w
        0xDF, 0xEF,                      #    DJNZ R7,w
        0xA5,                            # debug breakpoint -> halt
    ])


def debug_works(dbg):
    # The DEBUG_LOCKED status bit is only refreshed on power-up, so after a
    # chip erase it can still read 1. Test whether debug instructions execute.
    return dbg.instr(0x74, 0x5A) == 0x5A and dbg.instr(0x74, 0xA5) == 0xA5


def wait_halted(dbg, timeout=2.0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if dbg.getStatus() & ST_CPU_HALTED:
            return True
        time.sleep(0.01)
    return False


def write_page(dbg, page, data):
    assert len(data) == PAGE_SIZE
    dbg.halt()
    write_xdata(dbg, RAM_BUF, data)
    write_xdata(dbg, RAM_ROUTINE, flash_routine(page))
    dbg.instri(0x02, RAM_ROUTINE)        # LJMP routine (sets PC)
    pc = dbg.getPC()
    if pc != RAM_ROUTINE:
        raise IOError("Could not set PC (got 0x%04X, wanted 0x%04X)" % (pc, RAM_ROUTINE))
    dbg.resume()
    if not wait_halted(dbg):
        dbg.halt()
        raise IOError("Flash routine timed out on page %d (status %s)"
                      % (page, status_str(dbg.getStatus())))


def load_hex(path):
    mem = {}
    base = 0
    with open(path) as f:
        for ln, line in enumerate(f, 1):
            line = line.strip()
            if not line:
                continue
            if line[0] != ':':
                raise ValueError("%s:%d: not Intel HEX" % (path, ln))
            rec = bytes.fromhex(line[1:])
            if sum(rec) & 0xFF:
                raise ValueError("%s:%d: bad checksum" % (path, ln))
            n, addr, typ, data = rec[0], (rec[1] << 8) | rec[2], rec[3], rec[4:4 + rec[0]]
            if typ == 0x00:
                for i, b in enumerate(data):
                    mem[base + addr + i] = b
            elif typ == 0x01:
                break
            elif typ == 0x04:
                base = ((data[0] << 8) | data[1]) << 16
            elif typ == 0x02:
                base = ((data[0] << 8) | data[1]) << 4
    return mem


def cmd_info(dbg, args):
    print("Chip ID : 0x%04X" % dbg.chipID)
    print("Status  : %s" % status_str(dbg.getStatus()))
    print("PC      : 0x%04X" % dbg.getPC())


def cmd_erase(dbg, args):
    print("Status before : %s" % status_str(dbg.getStatus()))
    dbg.enter()
    dbg.sendFrame(CMD_CHPERASE)
    # On CC251x bit 7 is CHIP_ERASE_DONE: 0 while erasing, 1 when done
    t0 = time.time()
    time.sleep(0.05)
    while not (dbg.getStatus() & ST_ERASE_DONE):
        if time.time() - t0 > 5:
            sys.exit("Chip erase did not complete (status %s)" % status_str(dbg.getStatus()))
        time.sleep(0.02)
    print("Chip erase done in %.2fs" % (time.time() - t0))
    dbg.enter()                          # re-enter debug mode so lock state refreshes
    s = dbg.getStatus()
    print("Status after  : %s" % status_str(s))
    if s & ST_DEBUG_LOCKED:
        print("WARNING: still reports DEBUG_LOCKED (may need a power cycle)")
    # sanity check: debug instructions should now work
    a = dbg.instr(0x74, 0x5A)            # MOV A,#0x5A
    print("Debug instr test (expect 0x5A): 0x%02X" % a)


def cmd_write(dbg, args):
    mem = load_hex(args.file)
    if not mem:
        sys.exit("Empty hex file")
    lo, hi = min(mem), max(mem)
    print("Image: 0x%04X..0x%04X (%d bytes)" % (lo, hi, len(mem)))
    if hi >= FLASH_SIZE:
        sys.exit("Image does not fit in 32 KB flash")
    last_page = FLASH_SIZE // PAGE_SIZE - 1
    pages = sorted({a // PAGE_SIZE for a in mem})
    if last_page in pages and not args.allow_last_page:
        sys.exit("Image touches the last flash page (contains lock bits). "
                 "Use --allow-last-page if you really mean it.")
    if not debug_works(dbg):
        sys.exit("Chip is debug-locked. Run 'erase' first.")

    t0 = time.time()
    for page in pages:
        base = page * PAGE_SIZE
        data = bytearray(b"\xFF" * PAGE_SIZE)
        for a in range(base, base + PAGE_SIZE):
            if a in mem:
                data[a - base] = mem[a]
        print("Page %2d @0x%04X: write..." % (page, base), end=" ", flush=True)
        write_page(dbg, page, bytes(data))
        used = max(a for a in mem if a // PAGE_SIZE == page) - base + 1
        back = read_code(dbg, base, used)
        bad = [i for i in range(used) if back[i] != data[i]]
        if bad:
            i = bad[0]
            sys.exit("VERIFY FAILED at 0x%04X: wrote 0x%02X read 0x%02X (%d bad bytes)"
                     % (base + i, data[i], back[i], len(bad)))
        print("verify OK (%d bytes)" % used)
    print("Done in %.1fs" % (time.time() - t0))
    if args.run:
        cmd_run(dbg, args)


def cmd_read(dbg, args):
    if not debug_works(dbg):
        sys.exit("Chip is debug-locked; flash cannot be read.")
    size = args.size or FLASH_SIZE
    out = bytearray()
    for addr in range(0, size, 1024):
        out += read_code(dbg, addr, min(1024, size - addr))
        print("\r%d / %d" % (len(out), size), end="", flush=True)
    print()
    with open(args.file, "wb") as f:
        f.write(out)
    print("Saved %s" % args.file)


def read_xdata(dbg, addr, size):
    dbg.instri(0x90, addr)               # MOV DPTR,#addr
    out = bytearray()
    for _ in range(size):
        out.append(dbg.instr(0xE0) & 0xFF)  # MOVX A,@DPTR
        dbg.instr(0xA3)                  # INC DPTR
    return out


def cmd_diag(dbg, args):
    # Layout must match src/diag.h (little-endian)
    b = read_xdata(dbg, 0xFD00, 31)
    u16 = lambda i: b[i] | (b[i + 1] << 8)
    u32 = lambda i: u16(i) | (u16(i + 2) << 16)
    print("raw   :", b.hex(" "))
    if b[0] != 0xD6:
        print("No valid diag record (magic 0x%02X)" % b[0])
        return
    stages = {1: "power on", 2: "reset", 3: "init cmds", 4: "image data",
              5: "DC/DC on", 6: "refresh", 7: "DC/DC off", 8: "done"}
    fmt = lambda v: "timeout" if v == 0xFFFF else "%d ms" % v
    if b[29]:
        print("firmware         : %d.%d" % (b[29] >> 4, b[29] & 15))
    print("stage            : %d (%s)" % (b[1], stages.get(b[1], "?")))
    print("error            : %s" % ("none" if b[2] == 0 else "timeout in stage %d" % b[2]))
    print("BUSY after reset : %s" % ("high (ready)" if b[3] else "LOW (busy)"))
    print("BUSY before 0x04 : %s" % fmt(u16(10)))
    print("BUSY power on    : %s" % fmt(u16(4)))
    print("BUSY refresh     : %s" % fmt(u16(6)))
    print("BUSY power off   : %s" % fmt(u16(8)))
    print("updates done     : %d" % u16(12))
    print("wake-ups (taps)  : %d" % u16(14))
    print("watchdog resets  : %d" % b[28])
    print("idle timeouts    : %d (phone left on the label)" % b[30])
    print("dbg              : %08X %08X %08X" % (u32(16), u32(20), u32(24)))
    if b[29] and u32(16):  # main firmware: last image transfer (see xfer.c)
        frames, i2c, flash = u16(22), u16(20), u32(24)
        print("last transfer    : %d ms BEGIN..END, %d DATA frames (%.1f ms/frame)"
              % (u32(16), frames, u32(16) / max(frames, 1)))
        print("  label side     : I2C %d ms, flash writes %d ms -> phone/NFC/decode ~%d ms"
              % (i2c, flash, u32(16) - i2c - flash))


class _BitBangI2C:
    """Bit-banged I2C on CC2510 P0_4 (SDA) / P0_6 (SCL) via debug instructions."""

    P0 = 0x80
    P1 = 0x90
    P0INP = 0x8F
    P1INP = 0xF6
    P0DIR = 0xFD
    P1DIR = 0xFE
    P0SEL = 0xF3
    P1SEL = 0xF4

    BASE_P0DIR = 0x2B  # P0_0/1/3/5 outputs (panel off), SDA/SCL released
    SDA_BIT = 0x10     # P0_4
    SCL_BIT = 0x40     # P0_6

    def __init__(self, dbg):
        self.dbg = dbg
        self.p0dir = self.BASE_P0DIR

    def _w(self, sfr, val):
        self.dbg.instr(0x75, sfr, val & 0xFF)

    def _r(self, sfr):
        return self.dbg.instr(0xE5, sfr) & 0xFF

    def _set_dir(self, bit, low):
        nxt = (self.p0dir | bit) if low else (self.p0dir & ~bit)
        if nxt != self.p0dir:
            self.p0dir = nxt
            self._w(self.P0DIR, nxt)

    def power_on(self):
        self._w(self.P0SEL, 0x00)
        self._w(self.P0, 0x01)      # panel power off, SDA/SCL output latches low
        self._w(self.P0INP, 0x50)   # tristate SDA/SCL (external pull-ups on rail)
        self.p0dir = self.BASE_P0DIR
        self._w(self.P0DIR, self.p0dir)
        self._w(self.P1SEL, 0x00)
        self._w(self.P1INP, 0x02)   # P1_1 (FD) tristate
        self._w(self.P1, 0x11)      # P1_0 NTAG/flash rail on, P1_4 flash CS high
        self._w(self.P1DIR, 0x11)
        time.sleep(0.02)

    def power_off(self):
        self._set_dir(self.SDA_BIT | self.SCL_BIT, False)
        self._w(self.P1, 0x00)      # flash CS low, NTAG/flash rail off

    def _scl_rel(self, check_stretch=False):
        self._set_dir(self.SCL_BIT, False)
        if check_stretch:
            t0 = time.time()
            while not (self._r(self.P0) & self.SCL_BIT):
                if time.time() - t0 > 0.05:
                    raise IOError("I2C SCL stuck low (clock stretch timeout)")

    def _sda_low(self):
        self._set_dir(self.SDA_BIT, True)

    def _sda_rel(self):
        self._set_dir(self.SDA_BIT, False)

    def _scl_low(self):
        self._set_dir(self.SCL_BIT, True)

    def _start(self):
        self._sda_rel()
        self._scl_rel()
        self._sda_low()
        self._scl_low()

    def _stop(self):
        self._sda_low()
        self._scl_rel()
        self._sda_rel()

    def _wbyte(self, b):
        for i in range(8):
            if b & 0x80:
                self._sda_rel()
            else:
                self._sda_low()
            b <<= 1
            self._scl_rel(check_stretch=(i == 0))
            self._scl_low()
        self._sda_rel()
        self._scl_rel(check_stretch=True)
        ack = not (self._r(self.P0) & self.SDA_BIT)
        self._scl_low()
        return ack

    def _rbyte(self, ack):
        self._sda_rel()
        v = 0
        for i in range(8):
            self._scl_rel(check_stretch=(i == 0))
            v = (v << 1) | (1 if (self._r(self.P0) & self.SDA_BIT) else 0)
            self._scl_low()
        if ack:
            self._sda_low()
        else:
            self._sda_rel()
        self._scl_rel()
        self._scl_low()
        self._sda_rel()
        return v

    def read_block(self, addr, block):
        for _ in range(5):
            self._start()
            ok = self._wbyte(addr << 1) and self._wbyte(block)
            self._stop()
            if not ok:
                time.sleep(0.01)
                continue
            self._start()
            if not self._wbyte((addr << 1) | 1):
                self._stop()
                time.sleep(0.01)
                continue
            data = bytes(self._rbyte(i < 15) for i in range(16))
            self._stop()
            return data
        raise IOError("NTAG NACK reading block 0x%02X (addr 0x%02X)" % (block, addr))

    def write_block(self, addr, block, data):
        assert len(data) == 16
        for _ in range(5):
            self._start()
            ok = self._wbyte(addr << 1) and self._wbyte(block)
            if ok:
                for b in data:
                    if not self._wbyte(b):
                        ok = False
                        break
            self._stop()
            if ok:
                time.sleep(0.01)  # EEPROM write cycle (~4.1 ms)
                return
            time.sleep(0.01)
        raise IOError("NTAG NACK writing block 0x%02X (addr 0x%02X)" % (block, addr))


def cmd_ntag_unlock(dbg, args):
    if not debug_works(dbg):
        sys.exit("Chip is debug-locked. Run 'erase' first.")
    dbg.halt()
    i2c = _BitBangI2C(dbg)
    i2c.power_on()
    try:
        addr = 0x55
        try:
            blk0 = i2c.read_block(addr, 0x00)
        except IOError:
            addr = 0x02
            try:
                blk0 = i2c.read_block(addr, 0x00)
                print("NOTE: NTAG responded at 0x02 instead of 0x55; restoring 0x55.")
            except IOError:
                sys.exit("NTAG did not respond over I2C (checked 0x55 and 0x02).")

        blk38 = i2c.read_block(addr, 0x38)
        blk39 = i2c.read_block(addr, 0x39)
        blk3a = i2c.read_block(addr, 0x3A)
        blk1 = i2c.read_block(addr, 0x01)

        print("NTAG UID      : %s" % blk0[0:7].hex(":"))
        print("Static locks  : 0x%02X 0x%02X" % (blk0[10], blk0[11]))
        print("CC            : %s" % blk0[12:16].hex(" "))
        print("Dynamic locks : 0x%02X 0x%02X 0x%02X" % (blk38[8], blk38[9], blk38[10]))
        print("AUTH0         : 0x%02X  ACCESS: 0x%02X  PT_I2C: 0x%02X"
              % (blk38[15], blk39[0], blk39[12]))
        print("NC_REG        : 0x%02X  REG_LOCK: 0x%02X" % (blk3a[0], blk3a[6]))

        if blk3a[6] & 0x02:
            print("WARNING: REG_LOCK_I2C is set; configuration registers are locked.")

        was_locked = (
            blk0[10:12] != b"\x00\x00"
            or blk0[15] != 0x00
            or blk38[8:11] != b"\x00\x00\x00"
            or blk38[15] < 0xEB
        )

        # 1. Clear password access restrictions if set
        if blk39[0] != 0x00 or blk39[12] != 0x00:
            print("Clearing ACCESS / PT_I2C...")
            new39 = bytearray(16)
            new39[4:8] = b"\xFF\xFF\xFF\xFF"  # factory default PWD
            i2c.write_block(addr, 0x39, bytes(new39))

        # 2. Clear dynamic lock bytes and disable password protection (AUTH0 = 0xFF)
        if blk38[8:12] != b"\x00\x00\x00\x00" or blk38[15] != 0xFF:
            print("Clearing dynamic locks and AUTH0...")
            new38 = bytearray(blk38)  # keep user memory bytes 0..7
            new38[8:15] = b"\x00" * 7
            new38[15] = 0xFF
            i2c.write_block(addr, 0x38, bytes(new38))

        # 3. Clear static lock bytes and CC read-only bits; keep I2C addr = 0x55 (0xAA)
        if addr != 0x55 or blk0[10:12] != b"\x00\x00" or blk0[12] != 0xE1 or blk0[15] != 0x00:
            print("Clearing static locks and setting CC read/write...")
            new0 = bytearray(blk0)
            new0[0] = 0xAA  # byte 0 reads as 0x04 (UID0) but writes I2C slave addr << 1
            new0[10] = 0x00
            new0[11] = 0x00
            if new0[12] != 0xE1:
                new0[12:16] = b"\xE1\x10\x6D\x00"
            else:
                new0[15] = 0x00
            i2c.write_block(addr, 0x00, bytes(new0))
            addr = 0x55

        # 4. Ensure TRANSFER_DIR = 1 (required for NFC writes) and no stuck pass-through
        if (blk3a[0] & 0x01) == 0 or (blk3a[0] & 0x42) != 0:
            print("Updating NC_REG (TRANSFER_DIR=1)...")
            new3a = bytearray(blk3a)
            new3a[0] = (blk3a[0] & ~0x42) | 0x01
            i2c.write_block(addr, 0x3A, bytes(new3a))

        # 5. Replace factory/non-NDEF block 1 with an empty NDEF message when unlocking
        if was_locked and (blk1[0] != 0x03 or blk1.startswith(b"\x03\x1E\xD1\x01\x1A\x55\x04")):
            print("Initializing empty NDEF message...")
            i2c.write_block(addr, 0x01, b"\x03\x00\xFE" + b"\x00" * 13)

        # Verify
        v0 = i2c.read_block(0x55, 0x00)
        v38 = i2c.read_block(0x55, 0x38)
        v39 = i2c.read_block(0x55, 0x39)
        v3a = i2c.read_block(0x55, 0x3A)
        print("Verified after: static=%02X %02X CC=%s dyn=%02X %02X %02X AUTH0=%02X NC=%02X"
              % (v0[10], v0[11], v0[12:16].hex(" "), v38[8], v38[9], v38[10], v38[15], v3a[0]))
        if (v0[10:12] != b"\x00\x00" or v0[15] != 0x00 or
                v38[8:11] != b"\x00\x00\x00" or v38[15] < 0xEB or
                v39[0] != 0x00 or v39[12] != 0x00 or (v3a[0] & 0x01) == 0):
            sys.exit("NTAG unlock verification failed!")
        print("NTAG unlocked and writable over NFC.")
    finally:
        i2c.power_off()


def cmd_run(dbg, args):
    # RESUME alone is not enough: the chip stays in debug mode, where P2_1/P2_2
    # belong to the debug interface. A plain reset (no DC edges) is needed.
    try:
        dbg.sendFrame(CMD_RESET)
        print("Target reset: running firmware from flash (debug lines released)")
    except IOError:
        print("Proxy firmware has no RESET command (old sketch). Power-cycle the "
              "target (disconnect/reconnect its VDD) to run the firmware.")


def main():
    ap = argparse.ArgumentParser(description="CC2510 flash tool (CCLib_proxy)")
    ap.add_argument("-p", "--port", required=True)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("info")
    sub.add_parser("erase")
    sub.add_parser("ntag-unlock")
    w = sub.add_parser("write")
    w.add_argument("file")
    w.add_argument("--run", action="store_true", help="start program after writing")
    w.add_argument("--allow-last-page", action="store_true")
    r = sub.add_parser("read")
    r.add_argument("file")
    r.add_argument("--size", type=lambda s: int(s, 0))
    sub.add_parser("run")
    sub.add_parser("diag")
    args = ap.parse_args()

    dbg = open_dbg(args.port)
    try:
        {"info": cmd_info, "erase": cmd_erase, "ntag-unlock": cmd_ntag_unlock,
         "write": cmd_write, "read": cmd_read, "run": cmd_run,
         "diag": cmd_diag}[args.cmd](dbg, args)
        # Connecting halts the CPU in debug mode: let the label run again after a
        # read-only look (the reset is harmless, the firmware doesn't redraw).
        if args.cmd == "diag":
            cmd_run(dbg, args)
    finally:
        dbg.close()


if __name__ == "__main__":
    main()
