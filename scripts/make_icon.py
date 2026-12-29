#!/usr/bin/env python3
"""Generate the TEF668X Console icon PNG using only the Python standard library."""
import math
import struct
import sys
import zlib
from pathlib import Path


def png_chunk(tag: bytes, data: bytes) -> bytes:
    return (struct.pack(">I", len(data)) + tag + data +
            struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF))


def write_png(path: Path, width: int, height: int, rgba: bytes) -> None:
    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)
        raw.extend(rgba[y * stride:(y + 1) * stride])
    chunk = png_chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
    chunk += png_chunk(b"IDAT", zlib.compress(bytes(raw), 9))
    chunk += png_chunk(b"IEND", b"")
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk)


def render(size: int) -> bytes:
    pixels = bytearray(size * size * 4)
    peaks = [0.78, 0.52, 0.92, 0.64, 0.85, 0.46, 0.70, 0.55, 0.36]
    for y in range(size):
        fy = y / max(1, size - 1)
        for x in range(size):
            fx = x / max(1, size - 1)
            r = 10.0 + 12.0 * fy
            g = 17.0 + 22.0 * fy
            b = 25.0 + 32.0 * fy
            # Rounded-square border.
            edge = 0.035
            border = min(fx, 1 - fx, fy, 1 - fy)
            if border < edge and border > edge * 0.55:
                r, g, b = 45.0, 160.0, 125.0
            # Spectrum bars.
            bar_area = 0.62
            if 0.10 <= fx <= 0.90 and 0.30 <= fy <= 0.80:
                idx = int((fx - 0.10) / 0.80 * len(peaks))
                idx = max(0, min(len(peaks) - 1, idx))
                local = ((fx - 0.10) / 0.80 * len(peaks)) - idx
                bar_h = peaks[idx] * bar_area * (0.55 + 0.45 * (1.0 - abs(local - 0.5) * 2.0))
                base = 0.80
                if base - bar_h <= fy <= base:
                    t = (base - fy) / max(1e-6, bar_h)
                    r = 30.0 + 45.0 * t
                    g = 150.0 + 90.0 * (1.0 - t)
                    b = 190.0 + 55.0 * t
            # Center frequency marker.
            if abs(fx - 0.5) < 0.008 and 0.20 <= fy <= 0.82:
                r, g, b = 255.0, 200.0, 70.0
            # Subtle circular glow.
            d = math.hypot(fx - 0.5, fy - 0.5)
            glow = max(0.0, 1.0 - d * 2.4) * 12.0
            r += glow * 0.2
            g += glow * 0.9
            b += glow * 0.8
            i = (y * size + x) * 4
            pixels[i] = max(0, min(255, int(r)))
            pixels[i + 1] = max(0, min(255, int(g)))
            pixels[i + 2] = max(0, min(255, int(b)))
            pixels[i + 3] = 255
    return bytes(pixels)


def main() -> int:
    out = Path(sys.argv[1] if len(sys.argv) > 1 else "icon.png")
    size = int(sys.argv[2]) if len(sys.argv) > 2 else 512
    out.parent.mkdir(parents=True, exist_ok=True)
    write_png(out, size, size, render(size))
    print(f"wrote {out} ({size}x{size})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
