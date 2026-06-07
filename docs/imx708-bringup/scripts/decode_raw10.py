#!/usr/bin/env python3
"""Decode an IMX708 packed MIPI-RAW10 frame (V4L2 'RG10' / SRGGB10) to viewable images.

The Luckfox rkcif path delivers RG10 as **packed** MIPI RAW10 (4 pixels in 5
bytes), with each row padded to the V4L2 "Bytes per Line". For the 2x2-binned
2304x1296 mode that is BPL=3072 (2880 payload bytes/row + padding). See
docs/imx708-bringup/README.md "Layer 6" for the derivation.

Outputs next to the input file (prefix = input stem):
  <stem>_gray.png   full-res grayscale, no demosaic (cleanest view of the scene)
  <stem>_color.png  half-res demosaiced RGB (SRGGB 2x2), per-channel 2-98% stretch
  <stem>_color.jpg  same, JPEG

Usage:
  python3 decode_raw10.py /path/to/frame.raw
  python3 decode_raw10.py frame.raw --width 2304 --height 1296 --bpl 3072
"""
import argparse, hashlib, os, sys
import numpy as np
from PIL import Image


def unpack_raw10(path, W, H, BPL):
    packed_per_row = W * 5 // 4
    data = np.fromfile(path, dtype=np.uint8)
    need = H * BPL
    if data.size < need:
        sys.exit(f"file too small: {data.size} bytes < expected {need} "
                 f"({W}x{H} @ BPL {BPL})")
    data = data[:need].reshape(H, BPL)
    row = data[:, :packed_per_row].reshape(H, -1, 5)          # (H, W/4, 5)
    high = row[:, :, :4].astype(np.uint16) << 2               # 4 MSB-aligned px
    lsb = row[:, :, 4].astype(np.uint16)                      # 4x 2-bit LSBs
    low = np.stack([(lsb >> i) & 0x3 for i in (0, 2, 4, 6)], axis=2)
    return (high | low).reshape(H, W)                         # 0..1023


def stretch(ch):
    lo, hi = np.percentile(ch, 2), np.percentile(ch, 98)
    return ((ch - lo) / max(hi - lo, 1e-6) * 255).clip(0, 255)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("raw")
    ap.add_argument("--width", type=int, default=2304)
    ap.add_argument("--height", type=int, default=1296)
    ap.add_argument("--bpl", type=int, default=3072)
    a = ap.parse_args()

    px = unpack_raw10(a.raw, a.width, a.height, a.bpl).astype(np.float32)
    md5 = hashlib.md5(open(a.raw, "rb").read()).hexdigest()
    print(f"read {os.path.getsize(a.raw)} bytes  md5={md5}")
    print("pixel stats (10-bit): min/mean/max = %d/%.1f/%d" %
          (px.min(), px.mean(), px.max()))

    stem = os.path.splitext(a.raw)[0]

    # full-res grayscale, no demosaic
    g8 = (px * (255.0 / 1023.0)).clip(0, 255).astype(np.uint8)
    Image.fromarray(g8).save(stem + "_gray.png")

    # half-res demosaic from 2x2 Bayer blocks (SRGGB: R G / G B)
    b = px.reshape(a.height // 2, 2, a.width // 2, 2)
    R = b[:, 0, :, 0]
    G = (b[:, 0, :, 1] + b[:, 1, :, 0]) * 0.5
    B = b[:, 1, :, 1]
    rgb = np.dstack([stretch(R), stretch(G), stretch(B)]).astype(np.uint8)
    Image.fromarray(rgb).save(stem + "_color.png")
    Image.fromarray(rgb).save(stem + "_color.jpg", quality=92)

    print("wrote:", stem + "_gray.png", stem + "_color.png", stem + "_color.jpg")


if __name__ == "__main__":
    main()
