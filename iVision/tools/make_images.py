#!/usr/bin/env python3
"""Draws the test images in iVision/test/images with programs other than
ZXing, so the decoder test checks ZXing against an outside source.

  python3 -m venv venv && venv/bin/pip install segno python-barcode pillow
  venv/bin/python iVision/tools/make_images.py iVision/test/images

The 1D codes' bars come from python-barcode's encoders (build(): the
modules as '1'/'0'), the QR codes' modules from segno; both are drawn here,
module by module, with Pillow. Run with segno 1.6.6, python-barcode 0.16.1,
Pillow 13.0.0 (2026-12-17). Writes:

  <name>.pgm        one code on white with its quiet zone (binary PGM)
  scene_*.jpg       640x480 "camera frames" as JPEG (quality 85), for
                    libcamera's virtual camera: a grey, uneven, noisy
                    ground, codes turned a little, at a few pixels a module
                    (as JPEG only: the noise makes a PGM 200 KB compressed)
  expected.txt      file|format|text, one line per code (several lines for
                    a scene with several codes; "-" for none)
"""
import random
import sys
from pathlib import Path

import barcode
import segno
from PIL import Image, ImageFilter

QUIET_1D = 10  # modules each side (EAN asks 11/7, Code 128 10; ample here)


def linear(kind, data, px, height, quiet=QUIET_1D, **opts):
    code = barcode.get_barcode_class(kind)(data, **opts)
    modules = "".join(code.build())
    text = code.get_fullcode()
    w = (len(modules) + 2 * quiet) * px
    img = Image.new("L", (w, height), 255)
    for i, m in enumerate(modules):
        if m == "1":
            x0 = (quiet + i) * px
            img.paste(0, (x0, 0, x0 + px, height))
    return img, text


def qr(text, px, error="m"):
    q = segno.make_qr(text, error=error)
    rows = list(q.matrix_iter(scale=1, border=4))
    n = len(rows)
    img = Image.new("L", (n * px, n * px), 255)
    for y, row in enumerate(rows):
        for x, dark in enumerate(row):
            if dark:
                img.paste(0, (x * px, y * px, x * px + px, y * px + px))
    return img


def ground(rng, w=640, h=480):
    """An uneven, noisy grey: light falling off across the frame."""
    img = Image.new("L", (w, h))
    px = img.load()
    for y in range(h):
        for x in range(w):
            v = 150 + 50 * (1 - x / w) - 30 * (y / h) + rng.gauss(0, 6)
            px[x, y] = max(0, min(255, int(v)))
    return img


def place(scene, code_img, centre, angle, contrast=(40, 225)):
    """Puts a code on the scene: printed contrast (not pure black and
    white), turned, softened like a lens would."""
    lo, hi = contrast
    c = code_img.point(lambda v: lo + (hi - lo) * v // 255)
    mask = Image.new("L", c.size, 255)
    c = c.rotate(angle, resample=Image.BICUBIC, expand=True, fillcolor=0)
    mask = mask.rotate(angle, resample=Image.BICUBIC, expand=True, fillcolor=0)
    c = c.filter(ImageFilter.GaussianBlur(0.6))
    scene.paste(c, (centre[0] - c.size[0] // 2, centre[1] - c.size[1] // 2), mask)


def save_pgm(img, path):
    img.save(path, format="PPM")  # mode L writes a binary PGM (P5)


def main(out):
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    lines = []

    singles = [
        ("ean13", "EAN-13", linear("ean13", "400638133393", 2, 80)),
        ("upca", "UPC-A", linear("upca", "03600029145", 2, 80)),
        ("ean8", "EAN-8", linear("ean8", "9638507", 2, 60)),
        ("code128", "Code128", linear("code128", "BOX-0001/Lot 7", 2, 70)),
        ("code39", "Code39", linear("code39", "VISION-39", 2, 70, add_checksum=False)),
        # python-barcode draws ITF's narrow bar as 2 modules and the wide
        # as 5; ITF wants a quiet zone of 10 narrow bars: 20 modules, and 4
        # more.
        ("itf", "ITF", linear("itf", "00012345678905", 1, 70, quiet=24)),
    ]
    for name, fmt, (img, text) in singles:
        save_pgm(img, out / f"{name}.pgm")
        lines.append(f"{name}.pgm|{fmt}|{text}")

    qr_text = "iVision QR test 0123456789"
    save_pgm(qr(qr_text, 4), out / "qr.pgm")
    lines.append(f"qr.pgm|QRCode|{qr_text}")
    utf = "Größe 42 € ✓"
    save_pgm(qr(utf, 4), out / "qr_utf8.pgm")
    lines.append(f"qr_utf8.pgm|QRCode|{utf}")

    rng = random.Random(20261217)
    # A box label: EAN-13 turned 7 degrees, 3 px a module.
    s1 = ground(rng)
    place(s1, linear("ean13", "400638133393", 3, 120)[0], (300, 230), 7)
    # Two codes: a Code 128 and a QR code.
    s2 = ground(rng)
    place(s2, linear("code128", "PALLET-77", 3, 90)[0], (220, 150), -4)
    place(s2, qr("LOT 2026-12-17 A", 5), (470, 330), 12)
    # Nothing: a false read here would be a fault.
    s3 = ground(rng)
    for name, img in (("scene_ean13", s1), ("scene_two", s2), ("scene_none", s3)):
        img.save(out / f"{name}.jpg", quality=85)
    lines.append("scene_ean13.jpg|EAN-13|4006381333931")
    lines.append("scene_two.jpg|Code128|PALLET-77")
    lines.append("scene_two.jpg|QRCode|LOT 2026-12-17 A")
    lines.append("scene_none.jpg|-|-")

    (out / "expected.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("\n".join(lines))


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "test/images")
