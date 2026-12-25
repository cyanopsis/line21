#!/usr/bin/env python3
"""srt_sync.py - moves an SRT file (e.g. Swedish text from a Blu-ray/DVD) to
the LaserDisc side's time by comparing the pattern of caption starts with a
CC log from Line21 (cc-log-N.srt). The language does not matter.

Usage:
    python3 srt_sync.py cc-log.srt text.srt output.srt [--margin 1.0]

Steps:
 1. Start times in both files (the CC log's end times are not used: the box sets
    the end 0.1 s before the next caption).
 2. Coarse search: all shifts in steps of 0.25 s and four speeds
    (the same, 1001/1000, PAL fast 25/23.976 and the other way). Score = the number of
    text starts near a CC start (Gaussian weight, 0.6 s).
 3. Fine search around the best hit (0.02 s, scale ±0.1 %).
 4. A check per five-minute section (local shift) - shows cuts/drift.
 5. Captions before the first CC start or after the last CC end (± margin)
    are removed and listed for checking.
"""
import sys, argparse
import numpy as np
from srtlib import read, write, s2t


def score(cc, txt, off, scale, w=0.6):
    m = (txt - off) / scale               # film time -> side time
    idx = np.clip(np.searchsorted(cc, m), 1, len(cc) - 1)
    d = np.minimum(abs(cc[idx] - m), abs(cc[idx - 1] - m))
    return float(np.sum(np.exp(-(d / w) ** 2)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('cc'); ap.add_argument('text'); ap.add_argument('out')
    ap.add_argument('--margin', type=float, default=1.0)
    a = ap.parse_args()

    cc = read(a.cc); tx = read(a.text)
    ccs = np.array(sorted(c['start'] for c in cc))
    txs = np.array([t['start'] for t in tx])
    print(f'CC: {len(cc)} captions, {s2t(ccs[0])}–{s2t(cc[-1]["end"])}')
    print(f'Text: {len(tx)} captions, {s2t(txs[0])}–{s2t(tx[-1]["end"])}')

    # 2. coarse search (shift = film time − side time)
    lo = txs[0] - ccs[-1] - 60; hi = txs[-1] - ccs[0] + 60
    offs = np.arange(lo, hi, 0.25)
    results = []
    for scale in (1.0, 1001 / 1000, 23.976 / 25, 25 / 23.976):
        # film time = side time*scale + off; with PAL text the film runs faster
        sc = np.array([score(ccs, txs, o, scale) for o in offs])
        i = int(sc.argmax())
        second = sc[abs(offs - offs[i]) > 5].max()
        results.append((sc[i], scale, offs[i], np.median(sc), second))
        print(f'  scale {scale:.5f}: shift {offs[i]:9.2f} s  score {sc[i]:6.1f}'
              f'  (typical {np.median(sc):.1f}, best wrong {second:.1f})')
    best = max(results)
    _, scale0, off0, med, second = best

    # 3. fine search
    fine = (0, 0, 0)
    for scale in scale0 * np.arange(0.999, 1.00101, 0.00005):
        for off in np.arange(off0 - 3, off0 + 3, 0.02):
            s = score(ccs, txs, off, scale)
            if s > fine[0]: fine = (s, off, scale)
    s, off, scale = fine
    clarity = (s - med) / max(second - med, 1e-9)
    print(f'Best: shift {off:.2f} s, scale {scale:.5f}, score {s:.1f}.'
          f' The peak is {clarity:.1f} times higher than the best wrong one (counted above typical).')

    # 4. local shift per 5 min
    print('Local shift per five-minute section (side time):')
    for t0 in np.arange(0, ccs[-1] + 1, 300):
        sel = ccs[(ccs >= t0) & (ccs < t0 + 300)]
        if len(sel) < 8:
            print(f'  {int(t0//60):3d}–{int(t0//60)+5:3d} min: too few CC captions ({len(sel)})'); continue
        loc = np.arange(off - 3, off + 3, 0.02)
        # here CC is compared with the text, so that the section is decided by CC
        sc = [score(txs, sel * scale + o, 0, 1.0) for o in loc]
        j = int(np.argmax(sc))
        print(f'  {int(t0//60):3d}–{int(t0//60)+5:3d} min: {loc[j]:8.2f} s  ({len(sel)} CC)')

    # 5. build the output file
    first = ccs[0] - a.margin; last = cc[-1]['end'] + a.margin
    out, removed = [], []
    for t in tx:
        st = (t['start'] - off) / scale; sl = (t['end'] - off) / scale
        if st < first or st > last:
            if -30 < st - first < 0 or 0 < st - last < 30: removed.append((st, t['text']))
            continue
        out.append({'start': st, 'end': sl, 'raw': t['raw'], 'text': t['text']})
    write(a.out, out)
    d = np.array([np.min(abs(ccs - u['start'])) for u in out])
    print(f'Output file: {len(out)} captions. Starts within 0.5/1/2 s of a CC start: '
          + ' / '.join(f'{100*np.mean(d <= x):.0f} %' for x in (0.5, 1, 2)))
    if removed:
        print('Removed near the start/end of the side (check):')
        for st, txt in removed: print(f"  {'-' if st < 0 else ' '}{s2t(abs(st))}  {txt[:60]}")


if __name__ == '__main__':
    main()
