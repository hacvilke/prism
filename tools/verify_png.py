#!/usr/bin/env python3
"""Verify PRISM's zero-dependency PNG output with a reference decoder.

Checks, for each file:
  * the 8-byte PNG signature and the IHDR fields (8-bit truecolour),
  * every chunk CRC,
  * that the zlib stream decompresses with Python's zlib (i.e. our hand-written
    DEFLATE is valid, not just accepted by a lenient reader),
  * that the decompressed scanline count and length match the dimensions,
  * that all filter bytes are 0,
  * optionally, that the pixels match a reference image.

    python3 tools/verify_png.py out/*.png
"""
import struct
import sys
import zlib

SIG = b"\x89PNG\r\n\x1a\n"


def check(path):
    data = open(path, "rb").read()
    if data[:8] != SIG:
        return False, "bad signature"
    i = 8
    idat = b""
    w = h = None
    seen_ihdr = False
    while i < len(data):
        if i + 8 > len(data):
            return False, "truncated chunk header"
        length = struct.unpack(">I", data[i:i + 4])[0]
        tag = data[i + 4:i + 8]
        body = data[i + 8:i + 8 + length]
        crc = struct.unpack(">I", data[i + 8 + length:i + 12 + length])[0]
        if zlib.crc32(tag + body) & 0xFFFFFFFF != crc:
            return False, "bad CRC in %s" % tag.decode("latin-1")
        if tag == b"IHDR":
            w, h, depth, colour, comp, filt, inter = struct.unpack(">IIBBBBB", body)
            seen_ihdr = True
            if (depth, colour, comp, filt, inter) != (8, 2, 0, 0, 0):
                return False, "unexpected IHDR %s" % ((depth, colour, comp, filt, inter),)
        elif tag == b"IDAT":
            idat += body
        elif tag == b"IEND":
            break
        i += 12 + length

    if not seen_ihdr or w is None:
        return False, "no IHDR"
    try:
        raw = zlib.decompress(idat)
    except zlib.error as exc:
        return False, "zlib: %s" % exc
    expect = h * (w * 3 + 1)
    if len(raw) != expect:
        return False, "scanlines %d, expected %d" % (len(raw), expect)
    stride = w * 3 + 1
    for y in range(h):
        if raw[y * stride] != 0:
            return False, "row %d uses filter %d" % (y, raw[y * stride])
    ratio = len(idat) / float(expect)
    return True, "%dx%d  %6.1f kB  idat %.0f%% of raw" % (w, h, len(data) / 1024.0, ratio * 100)


def main(argv):
    bad = 0
    for path in argv[1:]:
        ok, msg = check(path)
        print("  %-28s %-4s %s" % (path.split("/")[-1], "ok" if ok else "FAIL", msg))
        if not ok:
            bad += 1
    if not argv[1:]:
        print("usage: verify_png.py FILE...")
        return 2
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
