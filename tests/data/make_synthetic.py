#!/usr/bin/env python3
"""Makes the made-up test films in tests/data. Nothing here comes from a real film.
Usage: python tests/data/make_synthetic.py   (rewrites the files; the result is always the same)

synthetic-cc.srt     the disc's closed captions as a CC recording would save them (disc time, two rows, capitals)
synthetic.srt        a Swedish-style subtitle file for the same film: 12.5 s later, timing off by up to +-0.3 s,
                     some captions merged or missing (as a real file made for another release), UTF-8 with CRLF
synthetic-1252.srt   the first 200 captions of synthetic.srt in Windows-1252
synthetic-4h-cc.srt  the closed captions of a four-hour film with dense dialogue, close to the
                     fingerprint's limit of 5000 captions (films up to 4 h)
"""
import os
import random

HERE = os.path.dirname(os.path.abspath(__file__))
WORDS = ("hej då ja nej kanske snart aldrig alltid huset bilen staden natten dagen vägen ljuset skogen sjön "
         "vi ni de han hon jag du går kommer ser vet tror vill måste kan ska borde fick hörde sade öppnade "
         "stängde väntade sprang tittade varför när hur var vem vad här där inte också bara redan fortfarande").split()
EN = ("THE A WE YOU THEY HE SHE GO COME SEE KNOW THINK WANT MUST CAN WILL SHOULD HEARD SAID OPENED CLOSED "
      "WAITED RAN LOOKED WHY WHEN HOW WHERE WHO WHAT HERE THERE NOT ALSO JUST ALREADY STILL HOUSE CAR CITY "
      "NIGHT DAY ROAD LIGHT FOREST LAKE").split()

def ts(ms):
    ms = max(0, int(round(ms)))
    return "%02d:%02d:%02d,%03d" % (ms // 3600000, ms // 60000 % 60, ms // 1000 % 60, ms % 1000)

def line(rng, words, lo, hi):
    return " ".join(rng.choice(words) for _ in range(rng.randint(lo, hi)))

def main():
    rng = random.Random(21)
    caps, t = [], 45000.0
    while t < 2 * 3600 * 1000:                       # a two-hour film, about 1500 captions
        d = rng.uniform(900, 4200)
        caps.append((t, t + d))
        r = rng.random()                              # mostly dialogue, now and then a scene without words
        t += d + (rng.uniform(150, 900) if r < 0.6 else rng.uniform(900, 5000) if r < 0.96 else rng.uniform(5000, 40000))
    with open(os.path.join(HERE, "synthetic-cc.srt"), "w", encoding="utf-8", newline="\r\n") as f:
        for i, (a, b) in enumerate(caps, 1):
            rows = [line(rng, EN, 2, 5)] + ([line(rng, EN, 2, 5)] if rng.random() < 0.5 else [])
            f.write("%d\n%s --> %s\n%s\n\n" % (i, ts(a), ts(b), "\n".join(rows)))
    srt, i = [], 0
    while i < len(caps):
        a, b = caps[i]
        r = rng.random()
        if r < 0.03:                                  # missing in this release
            i += 1
            continue
        if r < 0.08 and i + 1 < len(caps):            # two captions merged into one
            b = caps[i + 1][1]
            i += 1
        j = rng.uniform(-300, 300)
        text = line(rng, WORDS, 2, 6).capitalize() + "."
        if rng.random() < 0.4:
            text += "\n" + line(rng, WORDS, 2, 6).capitalize() + "?"
        if rng.random() < 0.05:
            text = "<i>" + text + "</i>"
        srt.append((a + 12500 + j, b + 12500 + j, text))
        i += 1
    with open(os.path.join(HERE, "synthetic.srt"), "w", encoding="utf-8", newline="\r\n") as f:
        for n, (a, b, text) in enumerate(srt, 1):
            f.write("%d\n%s --> %s\n%s\n\n" % (n, ts(a), ts(b), text))
    with open(os.path.join(HERE, "synthetic-1252.srt"), "w", encoding="cp1252", newline="\r\n") as f:
        for n, (a, b, text) in enumerate(srt[:200], 1):
            f.write("%d\n%s --> %s\n%s\n\n" % (n, ts(a), ts(b), text))
    long, t = [], 30000.0
    rng4 = random.Random(4)
    while t < 4 * 3600 * 1000 - 60000:               # four hours, about 1150 captions an hour
        d = rng4.uniform(700, 3000)
        long.append((t, t + d))
        r = rng4.random()
        t += d + (rng4.uniform(150, 800) if r < 0.7 else rng4.uniform(800, 3200) if r < 0.985 else rng4.uniform(3200, 30000))
    with open(os.path.join(HERE, "synthetic-4h-cc.srt"), "w", encoding="utf-8", newline="\r\n") as f:
        for i, (a, b) in enumerate(long, 1):
            rows = [line(rng4, EN, 2, 5)] + ([line(rng4, EN, 2, 5)] if rng4.random() < 0.5 else [])
            f.write("%d\n%s --> %s\n%s\n\n" % (i, ts(a), ts(b), "\n".join(rows)))
    print("captions: CC %d, SRT %d, four-hour CC %d" % (len(caps), len(srt), len(long)))

if __name__ == "__main__":
    main()
