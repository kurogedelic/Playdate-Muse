#!/usr/bin/env python3
"""Generate jp16 Playdate font: cell 18x18, JP advance 16, ASCII proportional.
JP glyphs: Noto Sans CJK Bold 14px, 4x supersample, threshold 110 (thins strokes,
cleaner than Regular at 1-bit). ASCII: Noto Sans Medium 13px.
Also regenerates avatar.png (72x85, gamma 0.5 + threshold 190, drawn 1:1).
Prints ASCII advance table for main.c."""
from PIL import Image, ImageDraw, ImageFont
import os
base = os.path.join(os.path.dirname(__file__), "..", "Source")
old_fnt = os.path.join(base, "fonts", "jp14.fnt")
entries = []
for line in open(old_fnt, encoding="utf-8").read().splitlines()[1:]:
    name, _adv = line.split("\t")
    entries.append(" " if name == "space" else name)

JP = "/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc"
LAT = "/usr/share/fonts/truetype/noto/NotoSans-Medium.ttf"
CELL, SS = 18, 4
lat = ImageFont.truetype(LAT, 13)
adv = {}
for ch in entries:
    if ch == " ":
        adv[ch] = 5
    elif ord(ch) < 0x80:
        adv[ch] = max(4, round(lat.getlength(ch)) + 1)
    else:
        adv[ch] = 16

cols = 64
rows = (len(entries) + cols - 1) // cols
out = Image.new("L", (cols * CELL, rows * CELL), 255)
for i, ch in enumerate(entries):
    if ch == " ":
        continue
    x, y = (i % cols) * CELL, (i // cols) * CELL
    big = Image.new("L", (CELL * SS, CELL * SS), 255)
    d = ImageDraw.Draw(big)
    if ord(ch) < 0x80:
        f = ImageFont.truetype(LAT, 13 * SS)
        d.text((1 * SS, (CELL - 4) * SS), ch, font=f, fill=0, anchor="ls")
        th = 160
    else:
        f = ImageFont.truetype(JP, 14 * SS, index=0)
        d.text((1 * SS, (CELL - 3) * SS), ch, font=f, fill=0, anchor="ls")
        th = 110
    small = big.resize((CELL, CELL), Image.LANCZOS).point(lambda p: 255 if p > th else 0)
    out.paste(small, (x, y))
out = out.convert("1")
out.save(os.path.join(base, "fonts", "jp16-table-18-18.png"))
with open(os.path.join(base, "fonts", "jp16.fnt"), "w", encoding="utf-8") as fh:
    fh.write("tracking=0\n")
    for ch in entries:
        fh.write("%s\t%d\n" % ("space" if ch == " " else ch, adv[ch]))
print("font", out.size, "glyphs", len(entries))

# ASCII advance table for main.c (0x20..0x7e)
tbl = [adv.get(chr(c), 8) for c in range(0x20, 0x7f)]
print("static const uint8_t ascii_adv[95] = {")
for i in range(0, 95, 16):
    print("\t" + ",".join(str(v) for v in tbl[i:i + 16]) + ",")
print("};")

# avatar: Jolly meat, crop, 72 wide native, gamma+threshold
src_path = os.path.expanduser(
    "~/workspace/avatars/avatar-options-1798259122496563145-2-1.webp")
src = Image.open(src_path).convert("RGBA")
bg = Image.new("RGBA", src.size, (255, 255, 255, 255))
bg.alpha_composite(src)
g = bg.convert("L")
g = g.crop(g.point(lambda p: 255 if p < 240 else 0).getbbox())
W = 72
H = int(g.height * W / g.width)
r = g.resize((W, H), Image.LANCZOS)
r = r.point(lambda p: int(255 * (p / 255) ** 0.5))
r = r.point(lambda p: 255 if p > 190 else 0).convert("1")
r.save(os.path.join(base, "avatar.png"))
print("avatar", r.size)
