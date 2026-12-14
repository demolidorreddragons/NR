#!/usr/bin/env python3
"""Regenerate the proportional menu bitmap font table.

Renders Noto Sans Regular (font option 01, Deniz choice
2026-12-13; no bold anywhere) into 48-row glyphs with a
per-character advance, mixed case included, and rewrites
the table between the GENERATED MENU FONT markers in
platform/ps4/gcn8/host/fps_bubble_raster.cpp.

Usage: python3 tools/gen_menu_font.py [path-to-NotoSans-Regular.ttf]
Requires Pillow. The generated table is committed; the
build itself does not run this script.
"""
import pathlib
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = pathlib.Path(__file__).resolve().parents[1]
RASTER = ROOT / "platform/ps4/gcn8/host/fps_bubble_raster.cpp"
FONT = sys.argv[1] if len(sys.argv) > 1 else (
    "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf")
CHARS = ("ABCDEFGHIJKLMNOPQRSTUVWXYZ"
         "abcdefghijklmnopqrstuvwxyz"
         "0123456789 -/.:%+()")
ROWS = 48
MAX_W = 48


def glyph_entry(font, ascent, descent, ch):
    adv_px = max(1, round(font.getlength(ch)))
    advance = max(2, round(adv_px * ROWS / (ascent + descent)))
    advance = min(advance, MAX_W)
    img = Image.new("L", (300, 300), 0)
    draw = ImageDraw.Draw(img)
    draw.text((20, 20), ch, font=font, fill=255)
    region = img.crop((20, 20, 20 + adv_px, 20 + ascent + descent))
    small = region.resize((advance, ROWS), Image.LANCZOS)
    rows = []
    for y in range(ROWS):
        bits = 0
        for x in range(advance):
            if small.getpixel((x, y)) > 100:
                bits |= 1 << (MAX_W - 1 - x)
        rows.append(bits)
    esc = ch.replace("\\", "\\\\").replace("'", "\\'")
    body = ",".join(hex(r) for r in rows)
    return "    {'%s', %d, {%s}}," % (esc, advance, body)


def main():
    font = ImageFont.truetype(FONT, 96)
    ascent, descent = font.getmetrics()
    entries = [glyph_entry(font, ascent, descent, ch) for ch in CHARS]
    src = RASTER.read_text()
    begin = "// BEGIN GENERATED MENU FONT"
    end = "// END GENERATED MENU FONT"
    head, rest = src.split(begin, 1)
    _, tail = rest.split(end, 1)
    table = (begin + " (tools/gen_menu_font.py)\n"
             + "\n".join(entries) + "\n    " + end)
    RASTER.write_text(head + table + tail)
    print("wrote %d glyphs to %s" % (len(entries), RASTER))


if __name__ == "__main__":
    main()
