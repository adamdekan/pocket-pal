#!/usr/bin/env python3
"""Render Fredoka (SIL OFL 1.1) into main/font_data.c: ASCII, 4 bits a pixel, three sizes.

usage: mkfont.py Fredoka.ttf ../main/font_data.c
"""
import sys
from PIL import Image, ImageDraw, ImageFont

ttf, out = sys.argv[1:]
SIZES = [("small", 22, 500), ("body", 28, 500), ("title", 42, 600)]
o = ["/* SPDX-License-Identifier: OFL-1.1 */", "/**", " * @file font_data.c",
     " * @brief Fredoka, rendered by tools/mkfont.py. Do not edit.", " */", '#include "gfx.h"', ""]
for name, px, wght in SIZES:
    f = ImageFont.truetype(ttf, px)
    f.set_variation_by_axes([wght, 100] if f.get_variation_axes()[0]["name"] in (b"Weight", "Weight") else [100, wght])
    asc, desc = f.getmetrics()
    h = asc + desc
    data, glyphs = bytearray(), []
    for c in range(32, 127):
        adv = round(f.getlength(chr(c)))
        w = adv + 2
        im = Image.new("L", (w, h))
        ImageDraw.Draw(im).text((1, 0), chr(c), font=f, fill=255)
        px_ = [v >> 4 for v in im.tobytes()]
        glyphs.append((len(data), w, adv))
        for y in range(h):
            row = px_[y * w:(y + 1) * w] + [0]
            data += bytes((row[i] << 4) | row[i + 1] for i in range(0, w, 2))
    o.append(f"static const uint8_t s_{name}_px[] = {{")
    o += ["    " + ", ".join(f"0x{b:02X}" for b in data[i:i + 20]) + "," for i in range(0, len(data), 20)]
    o += ["};", f"static const gfx_glyph_t s_{name}_gl[95] = {{"]
    o += [f"    {{ {a}U, {w}U, {adv}U }}," for a, w, adv in glyphs]
    o += ["};", f"const gfx_font_t gfx_font_{name} = {{ s_{name}_px, s_{name}_gl, {h}U }};", ""]
open(out, "w").write("\n".join(o))
