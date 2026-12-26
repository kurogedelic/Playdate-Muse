#!/usr/bin/env python3
"""Regenerate jp14 Playdate font from Noto Sans CJK JP.
Cell 16x16, ASCII advance 8 (space 4), JP advance 15.
Glyph order = .fnt order, space first with blank cell."""
from PIL import Image, ImageDraw, ImageFont
import os
base = os.path.join(os.path.dirname(__file__), "..", "Source", "fonts")
fnt_path = os.path.join(base, "jp14.fnt")
entries = []
for line in open(fnt_path, encoding="utf-8").read().splitlines()[1:]:
    name, adv = line.split("\t")
    entries.append((" " if name == "space" else name, int(adv)))
TTC = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"
font_ascii = ImageFont.truetype(TTC, 12, index=0)
font_jp = ImageFont.truetype(TTC, 13, index=0)
cols = 64
rows = (len(entries) + cols - 1) // cols
out = Image.new("L", (cols*16, rows*16), 255)
d = ImageDraw.Draw(out)
for i, (ch, adv) in enumerate(entries):
    if ch == " ":
        continue
    x, y = (i % cols)*16, (i//cols)*16
    f = font_ascii if ord(ch) < 0x80 else font_jp
    # anchor ls = left-baseline; baseline at y+13
    d.text((x+1, y+13), ch, font=f, fill=0, anchor="ls")
out = out.point(lambda p: 255 if p > 160 else 0).convert("1")
out.save(os.path.join(base, "jp14-table-16-16.png"))
print("generated", out.size, "glyphs", len(entries))
