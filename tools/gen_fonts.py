#!/usr/bin/env python3
"""Generate src/font_data.c: the firmware's fonts.

The fonts' sources are not kept in this repository. To regenerate:
  font_text   Newstroke, the stroke (plotter) font made for KiCad by Vladimir
              Uryvaev, CC0 (public domain): newstroke_font.cpp from
              http://vovanium.ru/_media/sledy/newstroke/newstroke-font.tgz
              (homepage http://vovanium.ru/sledy/newstroke/en)
  python3 tools/gen_fonts.py font_text=newstroke_font.cpp

The text font is a stroke font: each glyph is a few polylines that the
firmware draws with a round pen of any width at any size (src/gfx.c). Changes
to Newstroke made here: letters are set closer (TRACKING; the original
spacing suits a thin pen), the accents of capitals are lowered by a unit to
fit a smaller line height, and the glyphs in CUSTOM are replaced.

Character set (the firmware's internal 8-bit code page):
  0x20..0x7E  ASCII
  0x7F        replacement glyph (shown for characters the font lacks)
  0x80..      EXTRA below, in order; font_unicode[] maps them back to
              Unicode for the NDEF text reader (src/ntag.c)
Formats: see src/font.h.
"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "src", "font_data.c")

EXTRA = (
    [0x0410 + i for i in range(64)] +             # А..Я а..я
    [0x0401, 0x0451,                               # Ё ё
     0x0404, 0x0454, 0x0406, 0x0456, 0x0407, 0x0457, 0x0490, 0x0491,  # Є є І і Ї ї Ґ ґ
     0x040E, 0x045E,                               # Ў ў
     0x00B0, 0x2116, 0x20AC, 0x00AB, 0x00BB,       # ° № € « »
     0x2014, 0x2013])                              # em dash, en dash
FIRST = 0x20
REPLACEMENT = 0x7F
CODES = list(range(FIRST, 0x7F)) + [None] + EXTRA  # None = replacement glyph

# ---- stroke font -------------------------------------------------------------

# Design units (Hershey/Newstroke): capitals from y = -12 to the baseline at
# y = 9, x-height 14. Glyph y is stored relative to STROKE_TOP.
STROKE_TOP = -19     # the (lowered) accents of capitals
STROKE_BOTTOM = 17   # parentheses; descenders reach 16
TRACKING = -2        # added to every advance width
STROKE_XBIAS = 3     # stored x = x from the pen position + STROKE_XBIAS (overhangs)
DELTA = 5            # point-to-point steps of -DELTA..DELTA take one byte
# Newstroke's box for missing characters: used as our replacement glyph
NS_BOX = "F^K[KFYFY[K["


def ring(x0, y0, x1, y1, c=2):
    """Closed octagon in the box x0..x1, y0..y1, corners cut by c"""
    return [(x0 + c, y0), (x1 - c, y0), (x1, y0 + c), (x1, y1 - c), (x1 - c, y1),
            (x0 + c, y1), (x0, y1 - c), (x0, y0 + c), (x0 + c, y0)]


# Glyphs drawn here (Newstroke units, 'R' = 0): (left, right, polylines).
# Small rings get bigger than in Newstroke: they must stay open with the
# firmware's bold pen (about 3.6 units).
CUSTOM = {
    # "№" (a box in Newstroke): N, a raised o and a bar under it
    0x2116: (-13, 14, [[(-10, 9), (-10, -12), (0, 9), (0, -12)],
                       ring(4, -12, 10, -5), [(4, -1), (10, -1)]]),
    0x00B0: (-8, 8, [ring(-4, -12, 4, -4)]),            # °
    0x25: (-12, 12, [[(7, -12), (-7, 9)], ring(-9, -12, -1, -4), ring(1, 1, 9, 9)]),  # %
    # "-" is a wide minus sign in Newstroke (CAD use); in notes it is mostly a
    # hyphen: Newstroke's U+2010. The en dash, shorter than that minus
    # there, sits between hyphen and em dash.
    0x2D: (-6, 6, [[(-3, 2), (3, 2)]]),
    0x2013: (-8, 8, [[(-5, 2), (5, 2)]]),
}


def load_newstroke(path):
    """newstroke_font.cpp -> {codepoint: glyph string}. The array holds one
    Hershey-encoded string per code point from U+0020 on."""
    src = open(path, encoding="latin-1").read()
    body = src[src.index("newstroke_font[]"):]
    entry = re.compile(r'^[ \t]*"((?:[^"\\]|\\.)*)"[ \t]*,?[ \t]*(?:/\*[ \t]*U\+([0-9A-Fa-f]+))?',
                       re.M)
    glyphs, cp = {}, FIRST
    for s, u in entry.findall(body):
        if u and int(u, 16) != cp:
            sys.exit("%s: entry for U+%s found at U+%04X" % (path, u, cp))
        glyphs[cp] = s.encode("latin-1").decode("unicode_escape")
        cp += 1
    return glyphs


def hershey(s):
    """Hershey string -> (left, right, polylines); coordinates relative to
    'R', pen-up marked by " R"."""
    left, right = ord(s[0]) - 82, ord(s[1]) - 82
    lines, cur = [], []
    for i in range(2, len(s) - 1, 2):
        if s[i] == " " and s[i + 1] == "R":
            if cur:
                lines.append(cur)
            cur = []
            continue
        cur.append((ord(s[i]) - 82, ord(s[i + 1]) - 82))
    if cur:
        lines.append(cur)
    return left, right, lines


def stroke_glyph(cp, glyphs):
    """-> (advance, polylines: x from the pen position + STROKE_XBIAS,
    y from STROKE_TOP)"""
    if cp in CUSTOM:
        left, right, lines = CUSTOM[cp]
    else:
        s = glyphs.get(cp, NS_BOX) if cp is not None else NS_BOX
        left, right, lines = hershey(s)
    if cp is not None and chr(cp) in "ЙЎЁЇ":  # lower the accents by a unit
        lines = [[(x, y + 1) for x, y in p] if max(y for _, y in p) < -13 else p
                 for p in lines]
    lines = [[(x - left + STROKE_XBIAS, y - STROKE_TOP) for x, y in p] for p in lines]
    for p in lines:
        for x, y in p:
            assert 0 <= x < 32 and 0 <= y <= STROKE_BOTTOM - STROKE_TOP, (cp, x, y)
    return right - left + TRACKING, lines


def encode_lines(lines):
    """Polylines -> bytes (src/font.h): 0xC0|x, y = move to (x, y);
    0x80|x, y = line to (x, y); 0..120 = line by (code / 11 - 5, code % 11 - 5)"""
    out = []
    for p in lines:
        if len(p) == 1:
            p = p * 2  # a dot
        x, y = p[0]
        out += [0xC0 | x, y]
        for nx, ny in p[1:]:
            dx, dy = nx - x, ny - y
            if abs(dx) <= DELTA and abs(dy) <= DELTA:
                out.append((dx + DELTA) * (2 * DELTA + 1) + dy + DELTA)
            else:
                out += [0x80 | nx, ny]
            x, y = nx, ny
    return out


def pack_stroke(fname, path, out):
    glyphs = load_newstroke(path)
    data, table, offsets = [], [], []
    for i, cp in enumerate(CODES):
        adv, lines = stroke_glyph(cp, glyphs)
        code = encode_lines(lines)
        ys = [y for p in lines for _, y in p] or [0]
        ymin, ymax = min(ys) // 2, (max(ys) + 1) // 2
        assert len(code) < 256 and 0 < adv < 32 and ymax < 32
        if i % 16 == 0:
            offsets.append(len(data))
        table.append(([len(code), adv | (ymin & 7) << 5, ymax | (ymin >> 3) << 5],
                      cp, adv, len(lines)))
        data += code
    out.append("// %s: derived from Newstroke by Vladimir Uryvaev (CC0 1.0, public domain)"
               % fname)
    out.append("static __code const uint8_t %s_glyphs[%d] = {" % (fname, 3 * len(table)))
    out.append("  // code length, advance | ymin, ymax | ymin")
    for b, cp, adv, n in table:
        out.append("  %s,  // %s  advance %d, %d strokes"
                   % (", ".join("0x%02X" % v for v in b), char_name(cp), adv, n))
    out.append("};")
    out.append("static __code const uint16_t %s_offsets[%d] = {" % (fname, len(offsets)))
    out.append("  " + ", ".join("%d" % o for o in offsets) + ",")
    out.append("};")
    out.append("static __code const uint8_t %s_code[%d] = {" % (fname, len(data)))
    for i in range(0, len(data), 16):
        out.append("  " + ", ".join("0x%02X" % b for b in data[i:i + 16]) + ",")
    out.append("};")
    out.append("__code const stroke_font_t %s = {%d, %d, %d, 0x%02X, 0x%02X, %s_glyphs, "
               "%s_offsets, %s_code};" % (fname, STROKE_BOTTOM - STROKE_TOP, 9 - STROKE_TOP,
                                         STROKE_XBIAS, FIRST, FIRST + len(CODES) - 1, fname,
                                         fname, fname))
    out.append("")
    return len(data) + 3 * len(table) + 2 * len(offsets)


def char_name(cp):
    if cp is None:
        return "replacement"
    if cp == 0x5C:
        return "backslash"
    return "U+%04X %s" % (cp, chr(cp)) if cp > 0x7E else "'%s'" % chr(cp)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-o", "--out", default=OUT)
    ap.add_argument("fonts", nargs="+", help="name=newstroke_font.cpp (stroke font)")
    a = ap.parse_args()

    lines = ["// Generated by tools/gen_fonts.py - do not edit.", "#include \"font.h\"", ""]
    sizes = []
    for spec in a.fonts:
        name, path = spec.split("=", 1)
        n = pack_stroke(name, path, lines)
        sizes.append("%s %d B" % (name, n))

    lines.append("// Unicode of the characters FONT_EXTRA_FIRST..")
    lines.append("__code const uint8_t font_extra_count = %d;" % len(EXTRA))
    lines.append("__code const uint16_t font_unicode[] = {")
    for i in range(0, len(EXTRA), 8):
        lines.append("  " + ", ".join("0x%04X" % c for c in EXTRA[i:i + 8]) + ",")
    lines.append("};")
    with open(a.out, "w", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print("wrote %s (%d glyphs, %d extra): %s" % (a.out, len(CODES), len(EXTRA), ", ".join(sizes)))


if __name__ == "__main__":
    main()
