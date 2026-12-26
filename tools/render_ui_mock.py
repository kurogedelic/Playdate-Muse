#!/usr/bin/env python3
"""Render v0.4.0 UI mock 400x240 using the actual jp14 font table + avatar,
mirroring main.c layout constants. Output: tools/ui-mock.png (+ -rec)."""
from PIL import Image, ImageDraw
import os
base = os.path.join(os.path.dirname(__file__), "..")
entries = []
for line in open(os.path.join(base, "Source/fonts/jp14.fnt"), encoding="utf-8").read().splitlines()[1:]:
    name, adv = line.split("\t")
    entries.append((" " if name == "space" else name, int(adv)))
table = Image.open(os.path.join(base, "Source/fonts/jp14-table-16-16.png")).convert("1")
cols = table.width // 16
glyph = {}
for i, (ch, adv) in enumerate(entries):
    x, y = (i % cols) * 16, (i // cols) * 16
    glyph[ch] = (table.crop((x, y, x + 16, y + 16)), adv)

def text_w(s):
    return sum(glyph.get(c, (None, 15))[1] for c in s)

def draw_text(im, s, x, y, white=False):
    for c in s:
        g, adv = glyph.get(c, (None, 15))
        if g is not None and c != " ":
            # glyph cell: white bg, black strokes; paste ink color on strokes
            mask = g.point(lambda p: 0 if p else 255)
            im.paste(255 if white else 0, (x, y), mask)
        x += adv
    return x

def wrap(s, maxw=232):
    lines, cur, w = [], "", 0
    for c in s:
        cw = glyph.get(c, (None, 15))[1]
        if w + cw > maxw and cur:
            lines.append(cur); cur, w = "", 0
            if c == " ":
                continue
        cur += c; w += cw
    if cur:
        lines.append(cur)
    return lines

MSGS = [
    ("muse", "やっほー。B長押しで喋って、離したら送信やで。"),
    ("leo", "hello from playdate"),
    ("muse", "届いたよ。Playdateからちゃんと見えてる。UIもうちょっとマシにしとくね。"),
    ("leo", "（音声メッセージ）"),
    ("muse", "音声も聞こえた。吹き出しとステータスバー付けたで、クランクでスクロールできる。"),
]

def render(rec=False):
    im = Image.new("L", (400, 240), 255)
    d = ImageDraw.Draw(im)
    # header
    d.rectangle([0, 0, 399, 25], fill=0)
    draw_text(im, "Playdate Muse", 8, 5, white=True)
    status = "オンライン"
    sw = text_w(status); sx = 392 - sw
    d.ellipse([sx - 16, 8, sx - 16 + 9, 8 + 9], fill=255)
    draw_text(im, status, sx, 5, white=True)
    # left rail
    d.line([72, 26, 72, 214], fill=0)
    av = Image.open(os.path.join(base, "Source/avatar.png")).convert("1")
    av = av.resize((int(110 * 0.53), int(150 * 0.53)), Image.LANCZOS).point(lambda p: 255 if p > 160 else 0)
    mask = av.point(lambda p: 0 if p else 255)
    im.paste(0, (7, 34), mask)
    draw_text(im, "Muse", 20, 122)
    if rec:
        draw_text(im, "REC", 24, 142)
    # chat (scrolled to bottom like follow_bottom)
    total = sum(len(wrap(t)) * 16 + 10 + 6 for _, t in MSGS)
    y = 32 - max(0, total - 176)
    for role, text in MSGS:
        lines = wrap(text)
        bw = max(text_w(l) for l in lines) + 16
        bh = len(lines) * 16 + 10
        if y + bh <= 28:
            y += bh + 6; continue
        if role == "leo":
            bx = 392 - bw
            d.rounded_rectangle([bx, y, bx + bw - 1, y + bh - 1], 7, fill=0)
            for j, l in enumerate(lines):
                draw_text(im, l, bx + 8, y + 5 + j * 16, white=True)
        else:
            d.rounded_rectangle([80, y, 80 + bw - 1, y + bh - 1], 7, outline=0)
            for j, l in enumerate(lines):
                draw_text(im, l, 88, y + 5 + j * 16)
        y += bh + 6
    if rec:
        d.rounded_rectangle([96, 84, 96 + 223, 84 + 63], 10, fill=0)
        d.ellipse([112, 100, 127, 115], fill=255)
        draw_text(im, "REC 0:03", 138, 100, white=True)
        draw_text(im, "release B to send", 138, 120, white=True)
        d.rectangle([112, 136, 112 + 191, 136 + 5], outline=255)
        d.rectangle([113, 137, 113 + 110, 140], fill=255)
    # footer
    d.line([0, 214, 399, 214], fill=0)
    draw_text(im, "A:hello  B長押し:録音  crank:scroll", 8, 220)
    return im

for rec, name in [(False, "ui-mock.png"), (True, "ui-mock-rec.png")]:
    out = render(rec)
    out.resize((800, 480), Image.NEAREST).save(os.path.join(os.path.dirname(__file__), name))
    print(name)
