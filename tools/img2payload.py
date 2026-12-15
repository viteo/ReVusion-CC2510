#!/usr/bin/env python3
"""Reference image converter + frame generator for the tag firmware.

  python img2payload.py photo.jpg              -> photo.esl.png (preview)
                                                   photo.esl.bin (payload)
                                                   photo.esl.frames.txt
  options: --fit crop|pad   --dither fs|none   --rotate 0|90|180|270
           --width N --height N  (panel size in native scan order, default
                                  400x300 = VUSION 4.2 BWR GL340)

Frames: protocol v1, see PROTOCOL.md and src/xfer.h. Each line of frames.txt
is a raw NTAG FAST_WRITE command: "tx A6 F0 FF <64 bytes>".
This script is the reference encoder for custom sender implementations.
"""
import argparse
import struct

from PIL import Image

W, H = 400, 300
PALETTE = [(255, 255, 255), (0, 0, 0), (200, 0, 0)]  # white, black, red


def prepare(img, fit, rotate):
    img = img.convert("RGB")
    if rotate:
        img = img.rotate(-rotate, expand=True)
    if fit == "crop":
        scale = max(W / img.width, H / img.height)
    else:
        scale = min(W / img.width, H / img.height)
    img = img.resize((max(1, round(img.width * scale)), max(1, round(img.height * scale))),
                     Image.LANCZOS)
    canvas = Image.new("RGB", (W, H), (255, 255, 255))
    canvas.paste(img, ((W - img.width) // 2, (H - img.height) // 2))
    return canvas


def quantize(img, dither):
    """Map to {0 white, 1 black, 2 red}, optional Floyd-Steinberg in RGB."""
    px = [[list(img.getpixel((x, y))) for x in range(W)] for y in range(H)]
    out = [[0] * W for _ in range(H)]
    for y in range(H):
        for x in range(W):
            r, g, b = px[y][x]
            best = min(range(3), key=lambda i: (r - PALETTE[i][0]) ** 2 * 0.30 +
                       (g - PALETTE[i][1]) ** 2 * 0.59 + (b - PALETTE[i][2]) ** 2 * 0.11)
            out[y][x] = best
            if dither == "fs":
                er, eg, eb = (r - PALETTE[best][0], g - PALETTE[best][1], b - PALETTE[best][2])
                for dx, dy, f in ((1, 0, 7), (-1, 1, 3), (0, 1, 5), (1, 1, 1)):
                    xx, yy = x + dx, y + dy
                    if 0 <= xx < W and yy < H:
                        p = px[yy][xx]
                        p[0] += er * f / 16
                        p[1] += eg * f / 16
                        p[2] += eb * f / 16
    return out


def pack(idx):
    black = bytearray(W // 8 * H)
    red = bytearray(W // 8 * H)
    for y in range(H):
        for x in range(W):
            bit = 0x80 >> (x & 7)
            i = y * (W // 8) + (x >> 3)
            if idx[y][x] == 1:
                black[i] |= bit
            elif idx[y][x] == 2:
                red[i] |= bit
    return bytes(black + red)


def packbits(data):
    """Deterministic PackBits encoder (TIFF/Apple RLE).
    Runs of >= 3 equal bytes -> [257-run, byte] (run <= 128);
    everything else -> [count-1, literals...] (count <= 128)."""
    out = bytearray()
    i, n = 0, len(data)
    while i < n:
        r = 1
        while i + r < n and r < 128 and data[i + r] == data[i]:
            r += 1
        if r >= 3:
            out += bytes([257 - r, data[i]])
            i += r
            continue
        j = i
        while j < n and j - i < 128:
            if j + 2 < n and data[j] == data[j + 1] == data[j + 2]:
                break
            j += 1
        out.append(j - i - 1)
        out += data[i:j]
        i = j
    return bytes(out)


def unpackbits(data):
    out = bytearray()
    i = 0
    while i < len(data):
        h = data[i]
        i += 1
        if h < 128:
            out += data[i:i + h + 1]
            i += h + 1
        elif h > 128:
            out += bytes([data[i]]) * (257 - h)
            i += 1
    return bytes(out)


def frames(payload, fmt=1):
    """fmt 0 = raw, 1 = PackBits. BEGIN length always refers to the decoded
    payload."""
    def f(b):
        return b + bytes(64 - len(b))
    stream = packbits(payload) if fmt == 1 else payload
    out = [f(bytes([0x01, 0x01]) + struct.pack("<HHBI", W, H, fmt, len(payload)))]
    for seq, off in enumerate(range(0, len(stream), 60)):
        chunk = stream[off:off + 60]
        out.append(f(bytes([0x02]) + struct.pack("<HB", seq, len(chunk)) + chunk))
    out.append(f(bytes([0x03])))
    return out


def main():
    global W, H
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("--fit", choices=["crop", "pad"], default="crop")
    ap.add_argument("--dither", choices=["fs", "none"], default="fs")
    ap.add_argument("--rotate", type=int, choices=[0, 90, 180, 270], default=0)
    ap.add_argument("--format", choices=["raw", "packbits"], default="packbits")
    ap.add_argument("--width", type=int, default=W, help="panel width, native scan order")
    ap.add_argument("--height", type=int, default=H, help="panel height, native scan order")
    a = ap.parse_args()

    W, H = a.width, a.height
    if W % 8 or not (0 < W <= 0xFFFF and 0 < H <= 0xFFFF):
        ap.error("width must be a multiple of 8, dimensions 1..65535")

    base = a.image.rsplit(".", 1)[0] + ".esl"
    idx = quantize(prepare(Image.open(a.image), a.fit, a.rotate), a.dither)
    payload = pack(idx)

    prev = Image.new("RGB", (W, H))
    prev.putdata([PALETTE[idx[y][x]] for y in range(H) for x in range(W)])
    prev.save(base + ".png")
    with open(base + ".bin", "wb") as fh:
        fh.write(payload)
    fmt = 1 if a.format == "packbits" else 0
    if fmt == 1:
        packed = packbits(payload)
        assert unpackbits(packed) == payload, "PackBits round trip failed"
        print("packbits %d -> %d bytes (%.0f%%)" % (len(payload), len(packed),
                                                    100.0 * len(packed) / len(payload)))
    fr = frames(payload, fmt)
    with open(base + ".frames.txt", "w") as fh:
        for b in fr:
            fh.write("tx A6 F0 FF " + b.hex(" ").upper() + "\n")
    print("preview  %s.png" % base)
    print("payload  %s.bin  (%d bytes)" % (base, len(payload)))
    print("frames   %s.frames.txt  (%d frames)" % (base, len(fr)))


if __name__ == "__main__":
    main()
