#!/usr/bin/env python3
"""fxj2me: draw the add-in main-menu icon (fx-9860G: 30x19, black ink on white).

The calculator shows this bitmap next to the add-in name, so it is the Java
coffee cup alone; the text beside it is the .g1a name ("fxj2me").

usage: gen_icon.py [out.png]
"""
import struct
import sys
import zlib

W, H = 30, 19
INK = (0, 0, 0)
PAPER = (255, 255, 255)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "icon.png"
    g = [[0] * W for _ in range(H)]          # 0 paper, 1 ink

    def px(x, y):
        if 0 <= x < W and 0 <= y < H:
            g[y][x] = 1

    def hline(x0, x1, y):
        for x in range(x0, x1 + 1):
            px(x, y)

    # steam: two wisps rising from the cup
    for x, y in ((11, 0), (12, 1), (11, 2), (12, 3),
                 (16, 1), (17, 2), (16, 3)):
        px(x, y)

    # rim, walls, rounded bottom
    hline(8, 21, 5)
    for y in range(6, 13):
        px(8, y)
        px(21, y)
    hline(9, 20, 12)
    hline(11, 18, 13)

    # handle (a D on the right wall)
    for x in (22, 23):
        px(x, 7)
        px(x, 10)
    for y in (8, 9):
        px(24, y)

    # saucer
    hline(5, 26, 15)
    hline(8, 23, 16)

    # 8-bit RGB PNG, all filter bytes 0
    raw = bytearray()
    for y in range(H):
        raw.append(0)
        for x in range(W):
            raw.extend(INK if g[y][x] else PAPER)

    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data +
                struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff))

    png = (b"\x89PNG\r\n\x1a\n" +
           chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)) +
           chunk(b"IDAT", zlib.compress(bytes(raw), 9)) +
           chunk(b"IEND", b""))
    with open(out, "wb") as f:
        f.write(png)
    print(f"wrote {out} ({W}x{H})")


if __name__ == "__main__":
    main()
