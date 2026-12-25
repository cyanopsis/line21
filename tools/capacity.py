#!/usr/bin/env python3
"""Capacity figures from real subtitle files: how large films are, against
Line21's limits today. Prints numbers and file names only, never caption text, so it can be run on files that
must not leave the computer (provfiler/).

Usage: python tools/capacity.py <file or folder> [...]      (folders: every .srt in them, not subfolders)

Limits today (files.h, magic.h):
  file      FILE_MAX = 131 072 - 256 bytes per file
  fp        the fingerprint is a post of its own: it no longer limits the file's size
  fpcap     MAGIC_FP_MAX = 5000 CC captions in a fingerprint (CC has 1.6-1.8 times as many as the SRT
            file, so "fp full" is shown from 5000 / 1.8 SRT captions on)
  srtmax    MAGIC_SRT_MAX = 2000 start times read from the active file
  row       a row longer than 127 bytes is cut (srt.c, char row[2][128])
"""
import os
import re
import sys

FILE_MAX = 131072 - 256
FP_CAP = 5000
CC_PER_SRT = 1.8
SRT_MAX = 2000
TIME = re.compile(rb"(\d+):(\d\d):(\d\d)[,.](\d{1,3})\s*-->\s*(\d+):(\d\d):(\d\d)[,.](\d{1,3})")

def ms(h, m, s, f):
    return ((int(h) * 60 + int(m)) * 60 + int(s)) * 1000 + int(f.ljust(3, b"0"))

def measure(path):
    data = open(path, "rb").read()
    try:
        data.decode("utf-8")
        enc = "UTF-8"
    except UnicodeDecodeError:
        enc = "1252"
    starts, ends, rows_max, row_long, text_bytes = [], [], 0, 0, 0
    blocks = re.split(rb"\r?\n\r?\n", data)
    for b in blocks:
        m = TIME.search(b)
        if not m:
            continue
        g = m.groups()
        starts.append(ms(*g[:4])); ends.append(ms(*g[4:]))
        rows = [r for r in b[m.end():].splitlines() if r.strip()]
        rows_max = max(rows_max, len(rows))
        for r in rows:
            text_bytes += len(r)
            if len(r) > 127:
                row_long += 1
    n = len(starts)
    if not n:
        return None
    dur = (max(ends) - min(starts)) / 1000.0
    return {
        "name": os.path.basename(path), "bytes": len(data), "enc": enc, "captions": n,
        "minutes": dur / 60.0, "per_caption": len(data) / n, "per_hour": n / (dur / 3600.0) if dur > 0 else 0,
        "rows_max": rows_max, "row_long": row_long,
    }

def flags(r):
    f = []
    if r["bytes"] > FILE_MAX: f.append("TOO LARGE")
    if r["captions"] * CC_PER_SRT > FP_CAP: f.append("fp may be full")
    if r["captions"] > SRT_MAX: f.append("over 2000")
    if r["rows_max"] > 2: f.append("%d rows" % r["rows_max"])
    if r["row_long"]: f.append("%d long rows" % r["row_long"])
    return ", ".join(f) or "ok"

def main():
    paths = []
    for a in sys.argv[1:]:
        if os.path.isdir(a):
            paths += sorted(os.path.join(a, x) for x in os.listdir(a) if x.lower().endswith(".srt"))
        else:
            paths.append(a)
    rows = [r for r in (measure(p) for p in paths) if r]
    print("%-46s %8s %5s %6s %6s %6s %6s  %s" % ("file", "bytes", "enc", "capts", "min", "B/cap", "cap/h", "against today's limits"))
    for r in rows:
        print("%-46.46s %8d %5s %6d %6.0f %6.1f %6.0f  %s" % (r["name"], r["bytes"], r["enc"], r["captions"], r["minutes"],
              r["per_caption"], r["per_hour"], flags(r)))
    if rows:
        big = max(rows, key=lambda r: r["bytes"])
        many = max(rows, key=lambda r: r["captions"])
        print("\n%d files. Largest %d bytes (%s), most captions %d (%s). Median bytes per caption %.1f." % (
            len(rows), big["bytes"], big["name"], many["captions"], many["name"],
            sorted(r["per_caption"] for r in rows)[len(rows) // 2]))

if __name__ == "__main__":
    main()
