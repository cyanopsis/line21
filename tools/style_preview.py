#!/usr/bin/env python3
"""Pictures of "Preview" and "on TV" in Line21's own fonts, for the Subtitle style preview on the dashboard.

The page has none of the TV's fonts, so Teletext and VCR would look the same in the preview.
The words are drawn here from the glyphs in font.h (the Normal size, exactly what the TV shows), as white with the
glyph's coverage as alpha. page.html uses them as CSS masks, so color, box and outline still come from the page.

Usage: python3 tools/style_preview.py [font.h]   prints the CSS rules to paste into page.html (needs Pillow)
"""
import base64, io, re, sys
from PIL import Image

WORDS = ["Preview", "on TV"]
FAMILIES = ["Modern", "Teletext", "VCR"]          # font index 0-2 in font.h = the Normal sizes


def fonts(path):
    """{index: (over, under, {code: (x0, y0, b, h, adv4, pos)}, data bytes)} for the Normal sizes."""
    src = open(path, encoding="utf-8").read()
    out = {}
    for i in range(3):
        g = re.search(r"static const glyph_t glyphs%d\[\] = \{(.*?)\};" % i, src, re.S).group(1)
        d = re.search(r"static const uint8_t data%d\[\] = \{(.*?)\};" % i, src, re.S).group(1)
        glyphs = {}
        for m in re.finditer(r"\{(-?\d+),(-?\d+),(-?\d+),(\d+),(\d+),(\d+),(\d+)\}", g):
            v = [int(x) for x in m.groups()]
            glyphs[v[0]] = v[1:]
        data = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})", d))
        f = re.search(r'\{"%s", (\d+), (-?\d+), (-?\d+), glyphs%d,' % (FAMILIES[i], i), src)
        out[i] = (int(f.group(2)), int(f.group(3)), glyphs, data)
    return out


def word(font, text):
    over, under, glyphs, data = font
    xs, x = [], 0.0
    for ch in text:
        x0, y0, b, h, adv4, pos = glyphs[ord(ch)]
        xs.append((round(x) + x0, y0, b, h, pos))
        x += adv4 / 4
    w = max(int(round(x)), max(a + b for a, _, b, _, _ in xs))
    im = Image.new("LA", (w, over + under), (255, 0))
    for gx, y0, b, h, pos in xs:
        for r in range(h):
            for c in range(b):
                k = pos * 2 + r * b + c           # two pixels per byte, low nibble first
                v = (data[k // 2] >> (4 * (k % 2))) & 15
                if v:
                    a = max(im.getpixel((gx + c, over + y0 + r))[1], v * 17)
                    im.putpixel((gx + c, over + y0 + r), (255, a))
    return im


def main():
    f = fonts(sys.argv[1] if len(sys.argv) > 1 else "font.h")
    for i, name in enumerate(FAMILIES):
        for n, text in enumerate(WORDS):
            im = word(f[i], text)
            buf = io.BytesIO()
            im.save(buf, "PNG", optimize=True)
            uri = base64.b64encode(buf.getvalue()).decode()
            print(".pv%d%d{--w:%d;--h:%d;--m:url(data:image/png;base64,%s)}" % (i, n, im.width, im.height, uri))


if __name__ == "__main__":
    main()
