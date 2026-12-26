#!/usr/bin/env python3
"""Render v0.4.1 UI mock 400x240 with actual jp16 font table + avatar,
mirroring main.c layout. Output tools/ui-mock-v041.png (+ -rec), 2x."""
from PIL import Image, ImageDraw
import os
base = os.path.join(os.path.dirname(__file__), "..")
entries = []
for line in open(os.path.join(base, "Source/fonts/jp16.fnt"), encoding="utf-8").read().splitlines()[1:]:
    name, adv = line.split("\t")
    entries.append((" " if name == "space" else name, int(adv)))
table = Image.open(os.path.join(base, "Source/fonts/jp16-table-18-18.png")).convert("1")
cols = table.width // 18
glyph = {}
for i, (ch, adv) in enumerate(entries):
    x, y = (i % cols) * 18, (i // cols) * 18
    glyph[ch] = (table.crop((x, y, x + 18, y + 18)), adv)

def text_w(s):
    return sum(glyph.get(c, (None, 16))[1] for c in s)

def draw_text(im, s, x, y):
    for c in s:
        g, adv = glyph.get(c, (None, 16))
        if g is not None and c != " ":
            mask = g.point(lambda p: 0 if p else 255)
            im.paste(0, (x, y), mask)
        x += adv
    return x

def wrap(s, maxw=264):
    lines, cur, w = [], "", 0
    for c in s:
        cw = glyph.get(c, (None, 16))[1]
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
    ("muse", "届いたよ。Playdateからちゃんと見えてる。"),
    ("leo", "（音声メッセージ）"),
    ("muse", "白背景に直したで。フォントも大きくしたし、アバターも潰れてないはず。"),
]

def render(rec=False):
    im = Image.new("L", (400, 240), 255)
    d = ImageDraw.Draw(im)
    status = "録音中" if rec else "オンライン"
    draw_text(im, "Playdate Muse", 8, 6)
    sw = text_w(status)
    d.rounded_rectangle([150, 4, 150 + sw + 29, 25], 11, outline=0)
    d.ellipse([158, 10, 167, 19], fill=0)
    draw_text(im, status, 173, 6)
    tb = "13:57  82%"
    draw_text(im, tb, 392 - text_w(tb), 6)
    d.rectangle([0, 29, 399, 30], fill=0)
    d.line([84, 31, 84, 214], fill=0)
    av = Image.open(os.path.join(base, "Source/avatar.png")).convert("1")
    mask = av.point(lambda p: 0 if p else 255)
    im.paste(0, (6, 38), mask)
    draw_text(im, "Muse", (84 - text_w("Muse")) // 2, 130)
    draw_text(im, status, (84 - sw) // 2, 152)
    if rec:
        d.ellipse([18, 178, 29, 189], fill=0)
        draw_text(im, "REC", 36, 176)
    chat = Image.new('L',(400,240),255)
    heights = [len(wrap(t)) * 18 + 12 for _, t in MSGS]
    total = sum(h + 7 for h in heights)
    y = 36 - max(0, total - 7 - 172)
    for (role, text), bh in zip(MSGS, heights):
        lines = wrap(text)
        bw = max(text_w(l) for l in lines) + 20
        if y + bh > 31:
            if role == "leo":
                bx = 392 - bw
                ImageDraw.Draw(chat).rounded_rectangle([bx, y, bx + bw - 1, y + bh - 1], 8, fill=255, outline=0, width=2)
                for j, l in enumerate(lines):
                    draw_text(chat, l, bx + 10, y + 6 + j * 18)
            else:
                ImageDraw.Draw(chat).rounded_rectangle([92, y, 92 + bw - 1, y + bh - 1], 8, fill=255, outline=0)
                for j, l in enumerate(lines):
                    draw_text(chat, l, 102, y + 6 + j * 18)
        y += bh + 7
    im.paste(chat.crop((85,31,400,214)),(85,31))
    if rec:
        d.rounded_rectangle([104, 80, 335, 151], 10, fill=255, outline=0, width=2)
        d.ellipse([122, 96, 137, 111], fill=0)
        draw_text(im, "REC 0:03", 148, 96)
        draw_text(im, "離したら送信", 148, 116)
        d.rectangle([122, 138, 317, 144], outline=0)
        d.rectangle([123, 139, 233, 143], fill=0)
    d.line([0, 214, 399, 214], fill=0)
    draw_text(im, "A:hello   B長押し:録音   crank:scroll", 8, 219)
    return im

for rec, name in [(False, "ui-mock-v041.png"), (True, "ui-mock-v041-rec.png")]:
    out = render(rec)
    out.resize((800, 480), Image.NEAREST).save(os.path.join(os.path.dirname(__file__), name))
    print(name)
