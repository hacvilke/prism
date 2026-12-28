"""Minimal, dependency-free PNG writer (8-bit RGB, zlib-compressed)."""

from __future__ import annotations

import os
import struct
import zlib

import numpy as np


def write_png(path: str, rgb: np.ndarray) -> None:
    """`rgb` is a (H, W, 3) array of uint8 values, rows top to bottom."""
    rgb = np.asarray(rgb, dtype=np.uint8)
    h, w, c = rgb.shape
    assert c == 3, "expected an (H, W, 3) RGB image"
    raw = np.empty((h, w * 3 + 1), dtype=np.uint8)
    raw[:, 0] = 0                      # filter type 0 (none) per scanline
    raw[:, 1:] = rgb.reshape(h, w * 3)

    def chunk(tag: bytes, data: bytes) -> bytes:
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    parent = os.path.dirname(os.path.abspath(path))
    os.makedirs(parent, exist_ok=True)      # a fresh checkout has no out/
    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n")
        fh.write(chunk(b"IHDR", ihdr))
        fh.write(chunk(b"IDAT", zlib.compress(raw.tobytes(), 9)))
        fh.write(chunk(b"IEND", b""))
