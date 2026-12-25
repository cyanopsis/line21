#!/usr/bin/env python3
"""Font tool for Line21.

Turns TTF/OTF fonts into anti-aliased glyphs with 4-bit coverage
(16 levels) and writes them as C data in font.h.

One pixel is 80 ns wide and one picture line (of 480) high, which
is close to square pixels for NTSC 4:3.

Usage: python3 tools/font.py <output.h>
DejaVu is read from the system (a Linux path; change it to run elsewhere), VT323 and
Bedstead from tools/fonts/. Needs Pillow and fontTools.
"""
import os
import re
import sys
from PIL import Image, ImageChops, ImageDraw, ImageFont

# Three families in two sizes, Normal and Small. The index in the firmware is
# family + FONT_FAMILIES * size, so 0-2 are the Normal sizes (what settings.ts held before) and 3-5 the Small ones.
# Each entry: (name in the firmware, kind, source, size). For "ttf" the size is the x-height in pixels, for "teletext"
# the TV pixels per teletext dot (horizontal, vertical).
HERE = os.path.dirname(os.path.abspath(__file__))
DEJAVU = "/usr/share/fonts/truetype/dejavu/DejaVuSansCondensed-Bold.ttf"   # Debian/Ubuntu: fonts-dejavu-extra
VT323 = os.path.join(HERE, "fonts", "VT323-Regular.ttf")                  # SIL OFL 1.1, fonts/VT323-OFL.txt
BEDSTEAD = os.path.join(HERE, "fonts", "bedstead.c")                      # CC0, fonts/bedstead-COPYING.txt
FAMILIES = [("Modern", "ttf", DEJAVU), ("Teletext", "teletext", BEDSTEAD), ("VCR", "ttf", VT323)]
SIZES = [("Normal", 15, (2.5, 3.0)), ("Small", 13, (2.5 * 13 / 15, 2.6))]
FONTS = [(name, kind, src, ttf if kind == "ttf" else tt)
         for _, ttf, tt in SIZES for name, kind, src in FAMILIES]

# Character set: ASCII 32-126 plus Swedish and other characters common in subtitles
CHARS = ([chr(c) for c in range(32, 127)] + [chr(c) for c in range(0xA1, 0x100)]
          + list("–—‘’“”…♪™■℠€„‚•"))


def load(path, variant, size):
    f = ImageFont.truetype(path, size)
    if variant:
        f.set_variation_by_name(variant)
    return f


def x_height(f):
    l, t, r, b = f.getbbox("x", anchor="ls")
    return b - t


def choose_size(path, variant, target):
    """Smallest size (px) whose x-height is at least target pixels."""
    for s in range(10, 80):
        if x_height(load(path, variant, s)) >= target:
            return s
    raise ValueError("no size fits")


def has_char(path, ch):
    from fontTools.ttLib import TTFont
    if path not in _cmap:
        _cmap[path] = TTFont(path).getBestCmap()
    return ord(ch) in _cmap[path] or ch == " "


_cmap = {}


def glyph(f, ch):
    """Coverage (0-15) per pixel, plus the position relative to the pen and the baseline."""
    adv = f.getlength(ch)
    bbox = f.getbbox(ch, anchor="ls")
    if bbox[2] <= bbox[0] or bbox[3] <= bbox[1]:
        return dict(x0=0, y0=0, b=0, h=0, adv=adv, data=[])
    mask, off = f.getmask2(ch, mode="L", anchor="ls")
    b, h = mask.size
    px = [mask.getpixel((x, y)) for y in range(h) for x in range(b)]
    data = [(p * 15 + 127) // 255 for p in px]
    return dict(x0=off[0], y0=off[1], b=b, h=h, adv=adv, data=data)


# Teletext: Bedstead, a copy of the SAA5050 character generator (6 x 10 dots). Every dot is drawn as a
# rectangle with the SAA5050's diagonal smoothing, supersampled, a little bolder (as a modern TV's teletext), and
# reduced to TV pixels with 4-bit coverage, like the TTF fonts.
SS = 8                     # supersampling
BOLD = 0.5                 # extra stroke width in dots


def bedstead_table(path):
    tab = {}
    for m in re.finditer(r"\{\{([0-7,\s]+)\},\s*(0x[0-9a-fA-F]+|-1)", open(path).read()):
        rows = [int(v, 8) for v in m.group(1).replace(" ", "").split(",") if v]
        u = int(m.group(2), 16) if m.group(2) != "-1" else -1
        if u >= 0 and u not in tab and len(rows) == 9:
            tab[u] = rows + [0]
    tab.setdefault(0x2026, [0, 0, 0, 0, 0, 0, 0o25, 0, 0, 0])   # … is missing: three teletext dots
    tab.setdefault(0x20, [0] * 10)
    if 0x2D in tab:
        tab.setdefault(0xAD, tab[0x2D])                       # soft hyphen: drawn as a hyphen, as in DejaVu
    return tab


RING = (0xC5, 0xE5)        # Å and å get a drawn ring instead of the SAA5050's single dot


def teletext_glyph(rows, sx, sy, ring=False):
    XS, YS = 6, 10

    def px(x, y):
        return 0 if x < 0 or x >= XS or y < 0 or y >= YS else (rows[y] >> (XS - x - 1)) & 1
    W, H = round(XS * sx * SS), round(YS * sy * SS)
    im = Image.new("L", (W, H), 0)
    d = ImageDraw.Draw(im)
    ux, uy = sx * SS, sy * SS

    def poly(pts, x, y):   # pts in 0..100 within a dot, y up; x, y = the dot (y down)
        d.polygon([((x + a / 100) * ux, (y + 1 - b / 100) * uy) for a, b in pts], fill=255)
    Q = 25
    for x in range(XS):
        for y in range(YS):
            L, R, U, D = px(x - 1, y), px(x + 1, y), px(x, y - 1), px(x, y + 1)
            UL, UR, DL, DR = px(x - 1, y - 1), px(x + 1, y - 1), px(x - 1, y + 1), px(x + 1, y + 1)
            if px(x, y):
                tl = tr = bl = br = True
                if (UL and not U and not L) or (DR and not D and not R):
                    tr = bl = False
                if (UR and not U and not R) or (DL and not D and not L):
                    tl = br = False
                if L or UL or U:
                    tl = True
                if R or UR or U:
                    tr = True
                if L or DL or D:
                    bl = True
                if R or DR or D:
                    br = True
                p = []
                p += [(0, 0)] if bl else [(Q, 0), (0, Q)]
                p += [(0, 100)] if tl else [(0, 100 - Q), (Q, 100)]
                p += [(100, 100)] if tr else [(100 - Q, 100), (100, 100 - Q)]
                p += [(100, 0)] if br else [(100, Q), (100 - Q, 0)]
                poly(p, x, y)
            else:
                tl = L and U and not UL
                tr = R and U and not UR
                bl = L and D and not DL
                br = R and D and not DR
                if bl:
                    poly([(0, 0), (0, 100 - Q)] + ([(50, 50 - Q), (Q, 0)] if br else [(100 - Q, 0)]), x, y)
                if tl:
                    poly([(0, 100), (100 - Q, 100)] + ([(50 - Q, 50), (0, 100 - Q)] if bl else [(0, Q)]), x, y)
                if tr:
                    poly([(100, 100), (100, Q)] + ([(50, 50 + Q), (100 - Q, 100)] if tl else [(Q, 100)]), x, y)
                if br:
                    poly([(100, 0), (Q, 0)] + ([(50 + Q, 50), (100, Q)] if tr else [(100, 100 - Q)]), x, y)
    k = round(BOLD * sx * SS)
    pad = Image.new("L", (W + SS * 4, H), 0)
    pad.paste(im, (0, 0))
    im = wide = pad
    for dx in range(1, k + 1):
        wide = ImageChops.lighter(wide, ImageChops.offset(im, dx, 0))   # no wrap: padded on the right
    if ring:   # a ring in dot rows 0-1, over the (bolded) apex of column 3, stroke about 0.85 dot, 0.25 dot clear of row 2
        cx, w2 = 3.75 * ux, 1.45 * ux
        ImageDraw.Draw(wide).ellipse([cx - w2, 0, cx + w2, 1.75 * uy], outline=255, width=round(0.85 * ux))
    sm = wide.resize((round((W + SS * 4) / SS), round(YS * sy)), Image.BOX)
    bbox = sm.getbbox()
    adv = XS * sx
    base = round(7 * sy)          # the baseline under dot row 6
    if not bbox:
        return dict(x0=0, y0=0, b=0, h=0, adv=adv, data=[])
    x0, y0, x1, y1 = bbox
    data = [(sm.getpixel((x, y)) * 15 + 127) // 255 for y in range(y0, y1) for x in range(x0, x1)]
    return dict(x0=x0, y0=y0 - base, b=x1 - x0, h=y1 - y0, adv=adv, data=data)


def write_c(out):
    lines = []
    lines.append("// Generated by tools/font.py - do not edit by hand.")
    lines.append("// Glyphs with 4-bit coverage, two pixels per byte (low nibble first).")
    lines.append("#pragma once")
    lines.append("#include <stdint.h>")
    lines.append("")
    lines.append("typedef struct { uint16_t code; int8_t x0, y0; uint8_t b, h; uint16_t adv4; uint32_t pos; } glyph_t;")
    lines.append("typedef struct { const char *name; uint8_t px_size; int8_t over, under;")
    lines.append("                 const glyph_t *glyphs; uint16_t count; const uint8_t *data; } font_t;")
    lines.append("")
    info = []
    for i, (name, kind, path, size) in enumerate(FONTS):
        if kind == "ttf":
            s = choose_size(path, None, size)
            f = load(path, None, s)
            desc = f"{s} px, x-height {x_height(f)} px"
        else:
            tab = bedstead_table(path)
            s = round(10 * size[1])
            desc = f"teletext dots {size[0]:.2f} x {size[1]:.2f} px"
        # A character the family lacks (e.g. ♪ in VCR, ™ in Teletext) is taken from DejaVu at the size's x-height
        xh = SIZES[i // len(FAMILIES)][1]
        fallback = load(DEJAVU, None, choose_size(DEJAVU, None, xh))
        glyphs, data, over, under, missing = [], [], 0, 0, []
        for ch in CHARS:
            if kind == "ttf" and has_char(path, ch):
                g = glyph(f, ch)
            elif kind != "ttf" and ord(ch) in tab:
                if ord(ch) in RING:
                    g = teletext_glyph([0] + tab[ord(ch)][1:], *size, ring=True)   # the dot in row 0 is replaced
                else:
                    g = teletext_glyph(tab[ord(ch)], *size)
            elif has_char(DEJAVU, ch):
                missing.append(ch)
                g = glyph(fallback, ch)
            else:
                continue          # missing in all: the firmware shows ? instead
            pos = len(data)
            nib = g["data"]
            if len(nib) % 2:
                nib = nib + [0]
            for k in range(0, len(nib), 2):
                data.append(nib[k] | (nib[k + 1] << 4))
            glyphs.append((ord(ch), g["x0"], g["y0"], g["b"], g["h"], round(g["adv"] * 4), pos))
            if g["h"]:
                over = max(over, -g["y0"])
                under = max(under, g["y0"] + g["h"])
        lines.append(f"// {name} {SIZES[i // len(FAMILIES)][0]}: {desc}, {over} px above and {under} px below the baseline"
                     + (f"; from DejaVu: {''.join(missing)}" if missing else ""))
        lines.append(f"static const glyph_t glyphs{i}[] = {{")
        for g in glyphs:
            lines.append("  {%d,%d,%d,%d,%d,%d,%d}," % g)
        lines.append("};")
        lines.append(f"static const uint8_t data{i}[] = {{")
        for k in range(0, len(data), 24):
            lines.append("  " + ",".join(f"0x{v:02x}" for v in data[k:k + 24]) + ",")
        lines.append("};")
        lines.append("")
        info.append((name, s, over, under, len(glyphs), i, len(data)))
    lines.append(f"#define FONT_FAMILIES {len(FAMILIES)}   // font index = family + FONT_FAMILIES * size (0 Normal, 1 Small)")
    lines.append(f"#define FONT_COUNT {len(FONTS)}")
    lines.append("static const font_t fonts[FONT_COUNT] = {")
    for name, s, over, under, n, i, _ in info:
        lines.append(f'  {{"{name}", {s}, {over}, {under}, glyphs{i}, {n}, data{i}}},')
    lines.append("};")
    with open(out, "w", encoding="utf-8") as fh:
        fh.write("\n".join(lines) + "\n")
    for name, s, over, under, n, i, nb in info:
        print(f"{i}: {name}: {s} px, {over}+{under} px, {n} glyphs, {nb} + {n * 12} bytes")


if __name__ == "__main__":
    write_c(sys.argv[1] if len(sys.argv) > 1 else "font.h")
