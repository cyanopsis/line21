#!/usr/bin/env python3
"""Shows what a Line21 Magic Sync package (.l21) holds, as plain text.

    python l21_dump.py film.l21 [> film.txt]

The package: "L21P", format version, SRT length, fingerprint length
(4 bytes each, little-endian), the SRT file, the fingerprint block, CRC-32 of everything before it.
Format 3 has the SRT file's CRC-32 (its identity) after the lengths, so the file starts at 20 instead of 16.
The fingerprint block (files.c, fp_header_t) is "L21I" (or the older "L21H"/"L21G"): the subtitle
file's length and number of captions, the number of fingerprint captions, the first side start, the
number of side starts; then the rate (millionths), 8 x (confirmed seconds, furthest time followed),
the times (ms in the file), the checksums, and the other side starts.

The last column shows the subtitle in the file at that time. The fingerprint holds no text: it was
heard as closed captions on the disc, so the words differ (language, line breaks).
Reads the file only; nothing is written. Output can hold subtitle text from a commercial film:
don't commit it.
"""
import re
import struct
import sys
import zlib

# The magic values are 32-bit numbers ("L21I" = 0x4932314C), so in the file the bytes read "L12I"
MAGICS = {0x4932314C: "L21I", 0x4832314C: "L21H", 0x4732314C: "L21G"}


def hms(ms):
    sign = "-" if ms < 0 else ""
    ms = abs(ms)
    return "%s%d:%02d:%02d.%03d" % (sign, ms // 3600000, ms // 60000 % 60, ms // 1000 % 60, ms % 1000)


def srt_captions(text):
    caps = []
    for m in re.finditer(r"(\d+):(\d\d):(\d\d)[,.](\d{3})\s*-->\s*(\d+):(\d\d):(\d\d)[,.](\d{3})[^\n]*\n(.*?)(?:\n\s*\n|\Z)",
                         text, re.S):
        g = [int(x) for x in m.groups()[:8]]
        a = ((g[0] * 60 + g[1]) * 60 + g[2]) * 1000 + g[3]
        b = ((g[4] * 60 + g[5]) * 60 + g[6]) * 1000 + g[7]
        caps.append((a, b, " / ".join(l.strip() for l in m.group(9).strip().splitlines())))
    return caps


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    sys.stdout.reconfigure(errors="replace")   # a Windows console or file may not hold every letter
    d = open(sys.argv[1], "rb").read()
    if len(d) < 20 or struct.unpack_from("<I", d, 0)[0] != 0x5031324C:   # "L21P", bytes "L12P"
        sys.exit("Not a Line21 package.")
    ver, srt_len, fp_len = struct.unpack_from("<3I", d, 4)
    crc_ok = zlib.crc32(d[:-4]) & 0xFFFFFFFF == struct.unpack_from("<I", d, len(d) - 4)[0]
    at = 20 if ver >= 3 else 16
    print("Package: format %d, subtitle file %d bytes, fingerprint %d bytes, CRC %s" %
          (ver, srt_len, fp_len, "OK" if crc_ok else "WRONG (damaged)"))
    raw = d[at:at + srt_len]
    if ver >= 3:
        same = zlib.crc32(raw) & 0xFFFFFFFF == struct.unpack_from("<I", d, 16)[0]
        print("Made for the subtitle file with CRC-32 %08X: %s" % (struct.unpack_from("<I", d, 16)[0], "this one" if same else "NOT this one"))
    try:
        srt = raw.decode("utf-8")
    except UnicodeDecodeError:
        srt = raw.decode("cp1252", "replace")
    caps = srt_captions(srt)
    fp = d[at + srt_len:at + srt_len + fp_len]
    if len(fp) < 24 or struct.unpack_from("<I", fp, 0)[0] not in MAGICS:
        print("No fingerprint in the package.")
        return
    kind = MAGICS[struct.unpack_from("<I", fp, 0)[0]]
    length, captions, count, start0, n_starts = struct.unpack_from("<IIIiI", fp, 4)
    o = 24
    rate = 1.0
    sides = []
    if kind in ("L21H", "L21I"):
        rate = struct.unpack_from("<I", fp, o)[0] / 1e6
        o += 4
    if kind == "L21I":
        for k in range(8):
            conf, mx = struct.unpack_from("<Ii", fp, o + 8 * k)
            sides.append((conf, mx))
        o += 64
    times = struct.unpack_from("<%dI" % count, fp, o)
    o += 4 * count
    sums = struct.unpack_from("<%dH" % count, fp, o)
    o += 2 * count
    starts = [start0] if n_starts else []
    if n_starts > 1:
        starts += list(struct.unpack_from("<%di" % (n_starts - 1), fp, o))
    print("Fingerprint: %s, for a file of %d bytes and %d captions (the file in the package: %d bytes, %d captions)" %
          (kind, length, captions, srt_len, len(caps)))
    print("Rate: %.6f (1 = the file runs as fast as the disc)" % rate)
    print("Captions heard: %d" % count)
    print()
    print("Side starts (times in the file):")
    order = sorted(range(len(starts)), key=lambda k: starts[k])
    if not order:
        print("  none learned yet")
    for n, k in enumerate(order, 1):
        conf, mx = sides[k] if k < len(sides) else (0, -1)
        if conf == 0xFFFFFFFF:
            conf, mx = 0, -1
        end = starts[order[n]] if n < len(order) else (caps[-1][1] if caps else 0)
        print("  Side %d: starts %s, ends %s, confirmed %d s, followed to %s" %
              (n, hms(starts[k]), hms(end), conf, hms(mx) if mx >= 0 else "-"))
    print()
    print("%-14s %-6s %s" % ("Time in file", "Check", "Subtitle in the file at that time"))
    for t, s in sorted(zip(times, sums)):
        txt = next((c[2] for c in caps if c[0] <= t <= c[1]), "")
        print("%-14s %04x   %s" % (hms(t), s, txt))


if __name__ == "__main__":
    main()
