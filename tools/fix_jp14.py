#!/usr/bin/env python3
"""jp14 table fix: .fnt includes 'space' as first entry but table image
started at '!', shifting every glyph by one cell. Insert blank cell."""
from PIL import Image
import os
base = os.path.join(os.path.dirname(__file__), "..", "Source", "fonts")
path = os.path.join(base, "jp14-table-16-16.png")
im = Image.open(path).convert("1")
W, H = im.size; cw = ch = 16; cols, rows = W//cw, H//ch
cells = []
for i in range(cols*rows):
    x, y = (i % cols)*cw, (i//cols)*ch
    cells.append(im.crop((x, y, x+cw, y+ch)))
# sanity: first cell should currently contain '!' (non-blank)
assert cells[0].getbbox() is not None, "first cell blank already?"
blank = Image.new("1", (cw, ch), 1)  # white
cells = [blank] + cells[:-1]
out = Image.new("1", (W, H), 1)
for i, c in enumerate(cells):
    out.paste(c, ((i % cols)*cw, (i//cols)*ch))
out.save(path)
print("fixed", path, out.size)
