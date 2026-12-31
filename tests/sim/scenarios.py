#!/usr/bin/env python3
"""What a user does with the player, and what Line21 must make of it. Runs on the simulator (README.md).

    python3 tests/sim/scenarios.py [-v] [--check] [--many] [name ...]

-v: what Line21 printed in the runs that went wrong. --check: with gcc's memory and overflow checks. --many: 24 runs of each.

The film is tests/data/synthetic: the captions in the SRT file come FILE_LATE ms after the disc's, give or take 0.3 s.
Every scenario runs for several seeds and places. KNOWN: a fault that is known and not corrected; the run fails if it stops
happening (then take it out of the list), as in tests/files_power_test.c.
"""
import concurrent.futures
import json
import os
import re
import sys
import tempfile
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sim import DATA, Sim, build

FILE_LATE = 12500               # ms: the made-up SRT file is for another release of the film
SIDE2 = 3600                    # s: where side 2 starts in the film
NEAR = 1000                     # ms: subtitles closer than this are in time
START_NEAR = 1000               # ms: a side start closer than this is right
SYNCS_IN = 360                  # s: Magic Sync has found the place and confirmed it

class Wrong(Exception):
    pass

def check(ok, text):
    if not ok:
        raise Wrong(text)

def start(program, seed, choose=True):
    s = Sim(program, sides="0 %d" % SIDE2, seed=seed)
    s.upload(os.path.join(DATA, "synthetic.srt"), "film.srt")
    if choose:
        s.source(0)
    return s

def error(st):
    """How far the clock is from the right place in the file (ms)."""
    return st["clock"] - (st["film"] + FILE_LATE)

def in_time(st):
    return st["sync"] == "in sync" and abs(error(st)) < NEAR

def synced(s, what, seconds=SYNCS_IN):
    if s.until(in_time, seconds) is None:
        st = s.state()
        raise Wrong("%s: not in sync after %d s (%s, %+.1f s wrong)" % (what, seconds, st["sync"], error(st) / 1000))

def side_starts(s, *film_seconds):
    """The side starts learned are exactly these."""
    got, want = sorted(s.state()["starts"]), [f * 1000 + FILE_LATE for f in film_seconds]
    check(len(got) == len(want) and all(abs(a - b) < START_NEAR for a, b in zip(got, want)),
          "side starts learned: %s, should be %s" % ([round(g / 1000, 1) for g in got], [w / 1000 for w in want]))

# ---- the scenarios ----
def normal(s, place):
    """Play side 1 from the start, then side 2"""
    s.do("play")
    synced(s, "side 1")
    side_starts(s, 0)
    s.do("stop"); s.run(20)
    s.do("side", 2); s.run(30)
    s.do("play")
    synced(s, "side 2")
    side_starts(s, 0, SIDE2)

def to_the_end(s, what):
    """Plays the side to its end: in time all the way."""
    while s.state()["deck"] == "play":
        st = s.state()
        check(abs(error(st)) < NEAR, "%s, %.0f min into the film: %+.1f s wrong" % (what, st["film"] / 60000, error(st) / 1000))
        s.run(30)
    s.run(30)

def whole_film(s, place):
    """Both sides from start to end: in time all the way"""
    s.do("play")
    synced(s, "side 1")
    to_the_end(s, "side 1")
    s.do("side", 2); s.do("play")
    synced(s, "side 2")
    to_the_end(s, "side 2")

def turned_at_the_end(s, place):
    """Side 1 to its end and the disc turned: the start of side 2 is learned"""
    s.set("overlap", 2)
    turn(s, place)

def turn(s, place):
    s.do("play")
    synced(s, "side 1")
    s.do("skip", 2700 + place - s.state()["film"] / 1000); s.run(5)
    synced(s, "near the end of side 1")
    to_the_end(s, "side 1")
    s.do("side", 2); s.do("play")
    synced(s, "side 2")
    s.run(60)
    side_starts(s, 0, SIDE2)

def turned_after_an_overlap(s, place):
    """The same, but side 1's picture runs on 6 s past the place where side 2 starts, as seen on a real disc"""
    turn(s, place)

def skips(s, place):
    """Chapter skips forward and back"""
    s.do("play")
    synced(s, "start")
    for by in (300 + place, -200, 900, -1000 - place):
        s.do("skip", by); s.run(5)
        synced(s, "after a skip of %+d s" % by, 420)
    side_starts(s, 0)

def pauses(s, place):
    """Short and long pauses, and a player that resumes a little further on"""
    s.do("play")
    synced(s, "start")
    for length in (3, 40, 10, 300):
        s.do("pause"); s.run(length)
        s.do("play"); s.run(2)
        synced(s, "after a pause of %d s" % length)
    side_starts(s, 0)

def scan(s, place):
    """A scan forward"""
    s.do("play")
    synced(s, "start")
    s.do("scan", 1); s.run(8); s.do("play")
    synced(s, "after the scan", 420)
    side_starts(s, 0)

def middle_start(s, place):
    """Line21 gets its power in the middle of a side: that place is no side start"""
    s.do("playing", SIDE2 + 600 + place)
    s.run(400)
    synced(s, "side 2")
    s.do("pause"); s.run(5)
    side_starts(s)

def middle_start_paused(s, place):
    """Line21 gets its power while the disc is paused in the middle of a side"""
    s.do("paused", SIDE2 + 600 + place)
    s.run(30)
    s.do("play")
    s.run(400)
    synced(s, "side 2")
    s.do("pause"); s.run(5)
    side_starts(s)

def restart_middle(s, place):
    """Line21 loses its power during a side it knows"""
    s.do("play")
    s.run(400 + place)
    synced(s, "start")
    s.do("pause"); s.run(5); s.do("play"); s.run(60)      # saved at the pause
    side_starts(s, 0)
    s.restart(10)
    s.source(0)                                             # Line21 always starts with the subtitles off
    synced(s, "after the restart")
    side_starts(s, 0)

def early_pause(s, place):
    """A long pause before Magic Sync has confirmed the place"""
    s.do("play")
    s.run(12 + 50 + place / 4)
    s.do("pause"); s.run(40)
    s.do("play"); s.run(400)
    synced(s, "after the pause")
    s.do("pause"); s.run(5)
    starts = s.state()["starts"]
    check(all(abs(x - FILE_LATE) < START_NEAR for x in starts), "a false side start: %s s" % [round(x / 1000, 1) for x in starts])

def skip_then_pause(s, place):
    """In sync, a skip, and a long pause before the new place is found"""
    s.do("play")
    synced(s, "start")
    s.do("skip", 900 + place); s.run(10)
    s.do("pause"); s.run(60)
    s.do("play"); s.run(500)
    synced(s, "after the pause")
    s.do("pause"); s.run(5)
    side_starts(s, 0)

def from_the_start_again(s, place):
    """Stopped in the middle, the file chosen again, played from the start: the known side is recognized"""
    s.do("play")
    s.run(600 + place)
    synced(s, "start")
    s.do("stop"); s.run(30)
    s.source(-2); s.run(2); s.source(0); s.run(2)
    s.do("play")
    synced(s, "from the start again")
    side_starts(s, 0)

def add_timed(s, name, rate, late):
    """A second file for the same film, at another speed and late ms later."""
    def moved(m):
        h, mi, sec, ms = map(int, m.groups())
        t = max(0, int((((h * 60 + mi) * 60 + sec) * 1000 + ms) * rate + late))
        return "%02d:%02d:%02d,%03d" % (t // 3600000, t // 60000 % 60, t // 1000 % 60, t % 1000)
    with open(os.path.join(DATA, "synthetic.srt")) as f:
        text = re.sub(r"(\d+):(\d+):(\d+),(\d+)", moved, f.read())
    with tempfile.TemporaryDirectory() as tmp:
        with open(os.path.join(tmp, "timed.srt"), "w") as f:
            f.write(text)
        s.upload(os.path.join(tmp, "timed.srt"), name)

def side_1_then(s, place, middle, seconds=20):
    """Side 1, stopped; the disc is turned, and middle() does something with Line21 before or after Play."""
    s.do("play")
    synced(s, "side 1"); s.run(60 + place)
    s.do("stop"); s.run(seconds)
    s.do("side", 2)
    middle()
    synced(s, "side 2")
    side_starts(s, 0, SIDE2)

def turned_with_text_off(s, place):
    """The subtitles off while the disc is turned, and the file chosen again when side 2 plays"""
    def middle():
        s.source(-2); s.run(20)
        s.do("play"); s.run(20 + place / 2)
        s.source(0)
    side_1_then(s, place, middle)

def turned_and_chosen_before_play(s, place):
    """The subtitles off and on again while the disc is turned"""
    def middle():
        s.source(-2); s.run(20); s.source(0); s.run(5)
        s.do("play")
    side_1_then(s, place, middle)

def turned_and_chosen_again(s, place):
    """The same file chosen again just after side 2 has started"""
    def middle():
        s.do("play"); s.run(15 + place / 8)
        s.source(0)
    side_1_then(s, place, middle)

def turned_and_reset(s, place):
    """Reset to 0:00:00 just after side 2 has started"""
    def middle():
        s.do("play"); s.run(15 + place / 8)
        s.http("/control?cmd=reset", b"")
    side_1_then(s, place, middle)

def text_off_in_a_pause(s, place):
    """The subtitles off in the middle of a side, a long pause, and the file chosen again: no new side"""
    s.do("play")
    synced(s, "start"); s.run(300 + place)
    s.source(-2); s.run(120)
    s.do("pause"); s.run(60)
    s.do("play"); s.run(60)
    s.source(0)
    synced(s, "after the pause"); s.run(120)
    side_starts(s, 0)
    same_side(s)

def sides_of(s, slot=0):
    d = json.loads(s.http("/sides?slot=%d" % slot)[1])
    return d["playingUnknown"], d["sides"]

def same_side(s, nr=0, captions=20):
    """Side nr is still the one playing: it is followed further, and its captions grow with it"""
    unknown, a = sides_of(s); s.run(180); _, b = sides_of(s)
    check(not unknown and a[nr]["playing"], "%s: the side is not recognized" % s.state()["film"])
    check(b[nr]["maxMs"] > a[nr]["maxMs"] + 150000 and b[nr]["captions"] > a[nr]["captions"] + captions, "the side does not grow: %s -> %s" % (a[nr], b[nr]))
    check([x["start"] for x in a] == [x["start"] for x in b], "side starts %s -> %s" % (a, b))

def chosen_again_on_a_side(s, place):
    """The subtitles off and on, a new choice, and a reset in the middle of a side: it is still the same side"""
    s.do("play")
    synced(s, "start"); s.run(300 + place)
    s.source(-2); s.run(20); s.source(0); synced(s, "off and on"); s.run(60); same_side(s)
    s.source(0); synced(s, "chosen again"); s.run(60); same_side(s)
    s.http("/control?cmd=reset", b""); synced(s, "after the reset"); s.run(60); same_side(s)
    s.do("pause"); s.run(60); s.source(-2); s.run(5); s.do("play"); s.run(5)      # off in the pause
    s.source(0); synced(s, "off in the pause"); s.run(60); same_side(s)
    s.source(-2); s.run(20); s.do("skip", 200); s.run(20)                          # a skip changes no side
    s.source(0); synced(s, "after a skip"); s.run(60); same_side(s)

def other_side_with_text_off(s, place):
    """Both sides known, the disc turned with the subtitles off: the side before gets nothing from the next one"""
    s.do("play"); synced(s, "start"); s.run(60 + place); to_the_end(s, "side 1")
    s.run(20); s.do("side", 2); s.do("play"); synced(s, "side 2"); s.run(400)
    s.do("stop"); s.run(5); s.do("side", 1); s.run(20); s.do("play")
    synced(s, "side 1 again"); s.run(300)
    before = sides_of(s)[1]
    s.source(-2); s.run(30); s.do("stop"); s.run(5); s.do("side", 2); s.run(20); s.do("play"); s.run(600)
    s.source(0); synced(s, "side 2 again"); s.run(200)
    after = sides_of(s)[1]
    check(after[0]["maxMs"] == before[0]["maxMs"] and not after[0]["playing"], "side 1 grew: %s -> %s" % (before[0], after[0]))

def learned_again(s, place):
    """A forgotten side: its captions start over with the place it is followed to, though they are kept"""
    s.do("play"); synced(s, "start"); s.run(900 + place)
    start = sides_of(s)[1][0]["start"]
    s.source(-2); s.run(2)
    check(sides_of(s)[1][0]["captions"] > 100, "before: %s" % sides_of(s)[1])
    check(s.http("/forgetside?slot=0&start=%d" % start, b"")[0] == 200, "Forget")
    s.do("stop"); s.run(30); s.source(0); s.do("play")
    synced(s, "again"); s.run(100)
    one = sides_of(s)[1]
    s.run(300)
    two = sides_of(s)[1]
    check(len(one) == 1 and one[0]["captions"] < 80, "all the captions at once: %s" % one)
    check(two[0]["captions"] > one[0]["captions"] + 40, "they do not grow: %s -> %s" % (one, two))

def reset_after_a_pause(s, place):
    """A long pause in the middle of a side and then Reset to 0:00:00: no new side"""
    s.do("play")
    synced(s, "start"); s.run(300 + place)
    s.do("pause"); s.run(60)
    s.do("play"); s.run(3)
    s.http("/control?cmd=reset", b"")
    synced(s, "after the reset"); s.run(120)
    side_starts(s, 0)
    same_side(s)

def another_file_in_a_pause(s, place):
    """Another file for the same film, with other times, chosen in a long pause: no side starts there"""
    add_timed(s, "film-pal.srt", 0.959041, 30000)
    s.do("play")
    synced(s, "start"); s.run(600 + place)
    s.do("pause"); s.run(60)
    s.source(1); s.run(5)
    s.do("play"); s.run(900)
    st = s.state()
    check(st["sync"] == "in sync", "the other file is not in sync")
    check(not st["starts"], "a false side start: %s" % st["starts"])

def done_sides(s, slot=0):
    """The start in the film (s) of every side of the file, and whether it is Done, by the web page's rule."""
    d = json.loads(s.http("/sides?slot=%d" % slot)[1])
    return [(round((x["start"] - FILE_LATE) / 1000), x["green"] and x["maxMs"] >= (d["fileEnd"] if x["endBy"] == "file" else x["end"]) - 60000)
            for x in d["sides"]], d["done"]

def forget_the_next_side(s, place):
    """Side 2 forgotten: side 1 stays Done, also after a restart, and side 2 is learned again"""
    s.do("play")
    synced(s, "side 1")
    to_the_end(s, "side 1")
    s.run(20); s.do("side", 2); s.do("play")
    synced(s, "side 2"); s.run(60 + place)
    s.do("stop"); s.run(20)
    check(done_sides(s) == ([(0, True), (SIDE2, False)], False), "before: %s" % (done_sides(s),))
    start2 = max(s.state()["starts"])
    s.source(-2) if place % 2 else s.http("/control?cmd=reset", b"")       # the side in use can not be forgotten
    s.run(2)
    status, text = s.http("/forgetside?slot=0&start=%d" % start2, b"")
    check(status == 200, "Forget: %s" % text)
    check(done_sides(s) == ([(0, True)], False), "after Forget: %s" % (done_sides(s),))
    s.restart(); s.login(); s.source(0); s.run(5)
    check(done_sides(s) == ([(0, True)], False), "after a restart: %s" % (done_sides(s),))
    s.do("side", 2); s.do("play")
    synced(s, "side 2 again")
    side_starts(s, 0, SIDE2)
    to_the_end(s, "side 2 again")
    check(done_sides(s) == ([(0, True), (SIDE2, True)], True), "at the end: %s" % (done_sides(s),))

def late_lock_on_a_short_side(s, place):
    """A side of 29 min that is found only after 10 (no dialogue before): played through once, also with a pause, it is Done; with
    a third skipped it is not"""
    side2 = 29 * 60
    replace_disc(s, lambda captions, late: [c for c in captions if c[0] - late > 560000])
    s.do("sides", "0 %d" % side2)
    skips = place % 2
    s.do("play")
    synced(s, "side 1", 1200)
    if place % 4 == 0:
        s.do("pause"); s.run(60); s.do("play"); s.run(5)
    if skips:
        s.do("skip", 600); s.run(5)
        synced(s, "after the skip")
    to_the_end(s, "side 1")
    s.do("side", 2); s.do("play")
    synced(s, "side 2")
    sides = done_sides(s, 1)[0]
    check([d for _, d in sides] == [not skips, False] and abs(sides[1][0] - side2) < 2, "sides: %s" % (sides,))

def file_before_the_disc(s, place):
    """A file whose time 0 comes after the disc's start (side 1 starts before 0): the film is done, and only Forget changes it"""
    add_timed(s, "early.srt", 1.0, -FILE_LATE - 8000)
    s.source(1)
    s.do("play"); s.run(400 + place)
    while s.state()["deck"] == "play":
        s.run(60)
    s.run(20); s.do("side", 2); s.do("play"); s.run(400)
    while s.state()["deck"] == "play":
        s.run(60)
    s.run(20)
    def sides():
        d = json.loads(s.http("/sides?slot=1")[1])
        return d["done"], [(x["start"], x["captions"], x["green"]) for x in d["sides"]]
    done, both = sides()
    check(len(both) == 2 and both[0][0] < 0, "side starts: %s" % (both,))
    check(done and all(x[1] > 100 and x[2] for x in both), "the film is not done: %s %s" % (done, both))
    s.source(-2); s.run(2)
    check(sides() == (True, both), "from flash: %s" % (sides(),))
    status, text = s.http("/forgetside?slot=1&start=%d" % both[1][0], b"")
    check(status == 200, "Forget: %s" % text)
    check(sides() == (False, both[:1]), "after Forget: %s, before %s" % (sides(), both))

def bad_cc(s, place):
    """Weak captions: 5 % of the lines with a parity error, 5 % lost"""
    s.set("ccbad", 0.05); s.set("cclost", 0.05)
    s.do("play")
    synced(s, "start", 600)
    s.do("skip", 600 + place); s.run(5)
    synced(s, "after the skip", 600)
    side_starts(s, 0)

def player_off(s, place):
    """The player is switched off in the middle and played from the start"""
    s.do("play")
    s.run(500 + place)
    synced(s, "start")
    s.do("power", 0); s.run(60)
    s.do("power", 1); s.run(5); s.do("play")
    synced(s, "from the start again")
    side_starts(s, 0)

def picture_after(s, what, picture, lo, hi):
    """The disc's picture comes or goes between lo and hi seconds from now."""
    t = s.state()["t"]
    s.until(lambda st: st["picture"] == picture, 60, 0.02)
    took = s.state()["t"] - t
    check(lo <= took <= hi, "%s: the picture %s after %.2f s, on the real player %.2f to %.2f" % (what, "comes" if picture else "goes", took, lo, hi))

def real_session(s, place):
    """The buttons of a log from a real player, pressed at the same intervals: Line21 sees the picture go and come as there"""
    s.do("playing", SIDE2 + 20)                             # the side is known from before, but not where it starts
    s.run(600)
    synced(s, "side 2")
    s.do("skip", -500 - place / 4); s.run(5)
    synced(s, "back again"); s.run(60)
    side_starts(s)
    s.do("skip", 84)
    picture_after(s, "skip", False, 0.5, 0.9); picture_after(s, "skip", True, 1.8, 3.2)
    s.run(45)
    synced(s, "after the skip", 60)
    s.do("pause"); picture_after(s, "pause", False, 0.3, 0.7)
    s.run(47)
    s.do("play"); picture_after(s, "play after a pause", True, 0.5, 0.9)
    behind = error(s.state())
    check(-800 < behind < -300, "after the pause the clock is %+.0f ms wrong, on the real player -440 to -700" % behind)
    s.run(48)
    synced(s, "after the pause", 60)
    check(abs(error(s.state())) < 300, "after the pause: still %+.0f ms wrong" % error(s.state()))
    s.do("stop"); picture_after(s, "stop", False, 0.1, 0.6)
    s.run(41)
    s.do("play"); picture_after(s, "play after a stop", True, 11, 15)
    synced(s, "from the start of the side", 60)
    s.run(30)
    side_starts(s, SIDE2)

def replace_disc(s, change):
    """Another disc and file, made from the made-up film: change() gets and gives [start, end, text] for the captions."""
    def read(name):
        out = []
        with open(os.path.join(DATA, name), encoding="utf-8") as f:
            for part in f.read().strip().split("\n\n"):
                rows = part.split("\n")
                h = [int(x) for x in re.findall(r"\d+", rows[1])]
                out.append([((h[k] * 60 + h[k + 1]) * 60 + h[k + 2]) * 1000 + h[k + 3] for k in (0, 4)] + ["\n".join(rows[2:])])
        return out
    def write(path, captions):
        t = lambda ms: "%02d:%02d:%02d,%03d" % (ms // 3600000, ms // 60000 % 60, ms // 1000 % 60, ms % 1000)
        with open(path, "w", encoding="utf-8") as f:
            f.write("".join("%d\n%s --> %s\n%s\n\n" % (i + 1, t(a), t(b), x) for i, (a, b, x) in enumerate(captions)))
    disc, file = os.path.join(s.tmp.name, "disc.srt"), os.path.join(s.tmp.name, "file.srt")
    write(disc, change(read("synthetic-cc.srt"), 0)); write(file, change(read("synthetic.srt"), FILE_LATE))
    s.disc = disc
    s.do("disc", disc); s.do("sides", s.sides)
    s.upload(file, "changed.srt"); s.source(1)

def scene_that_comes_again(s, place):
    """A scene from side 1 comes again early on side 2 (seen in a log): not taken for side 1, and side 2 is learned"""
    a, b, to = 300000, 325000 + place * 200, SIDE2 * 1000 + 30000
    def change(captions, late):
        kept = [c for c in captions if not to - 2000 <= c[0] - late < to + b - a + 2000]
        return sorted(kept + [[c[0] - a + to, c[1] - a + to, c[2]] for c in captions if a <= c[0] - late < b])
    replace_disc(s, change)
    s.do("play")
    synced(s, "side 1"); s.run(600)
    s.do("skip", 2700 + place - s.state()["film"] / 1000); s.run(5)
    synced(s, "further on", 600)
    s.do("stop"); s.run(2580)
    s.do("side", 2); s.do("play")
    synced(s, "side 2", 600)
    s.run(300)
    side_starts(s, 0, SIDE2)

def quiet_film(s, place):
    """A film with little dialogue: Magic Sync goes on listening for as long as it needs"""
    replace_disc(s, lambda captions, late: [c for c in captions if int(c[0] - late + 400) // 1000 % 97 < 9])
    s.do("playing", 300 + place); s.run(5)
    synced(s, "start", 3000)

def wrong_file(s, place):
    """A file for another film: Magic Sync says so"""
    wrong = os.path.join(s.tmp.name, "wrong.srt")
    with open(os.path.join(DATA, "synthetic-4h-cc.srt"), encoding="utf-8") as f, open(wrong, "w", encoding="utf-8") as g:
        g.write(f.read(200000).rsplit("\n\n", 1)[0] + "\n")
    s.upload(wrong, "wrong.srt"); s.source(1)
    s.do("play"); s.run(2400 + place)
    check(s.state()["sync"] == "off" and any("No match in" in l for l in s.log), "no answer: %s" % s.state()["sync"])

def dashboard(s, place):
    """The web server while a film plays"""
    s.do("play")
    synced(s, "start")
    for path in ("/", "/status", "/files", "/system", "/sync", "/sides?slot=0", "/download?slot=0"):
        status, text = s.http(path)
        check(status == 200 and text, "%s gives %d" % (path, status))
    status, _ = s.http("/control?cmd=disclog&on=1", b"")
    check(status == 200, "the log does not start (%d)" % status)
    s.run(60)
    status, _ = s.http("/control?cmd=disclog&on=0", b"")
    check(status == 200, "the log does not stop (%d)" % status)
    status, text = s.http("/files")
    check("line21-log" in text, "no log in the list of files")
    s.cookie = ""
    check(s.http("/status")[0] == 401, "the dashboard answers without the PIN")

ALL = [normal, whole_film, turned_at_the_end, turned_after_an_overlap, skips, pauses, scan, middle_start, middle_start_paused, restart_middle, early_pause, skip_then_pause,
       from_the_start_again, turned_with_text_off, turned_and_chosen_before_play, turned_and_chosen_again, turned_and_reset, text_off_in_a_pause,
       reset_after_a_pause, chosen_again_on_a_side, other_side_with_text_off, learned_again, another_file_in_a_pause, forget_the_next_side, late_lock_on_a_short_side, file_before_the_disc, bad_cc, player_off, real_session, scene_that_comes_again, quiet_film, wrong_file, dashboard]
# scenario name: (text the error must hold, what is wrong)
KNOWN = {
    "middle_start_paused": ("side starts learned", "the picture comes later than BOOT_PICTURE_US after Line21 started, so the place where "
                            "the player was paused is taken for the start of a side"),
}
RUNS = [(1, 0), (2, 37), (3, 95), (4, 160)]   # seed, place (seconds added)
MANY = [(i, i * 11 % 240) for i in range(5, 25)]
ONCE = (whole_film, dashboard)

def one(program, f, seed, place):
    s = None
    try:
        s = start(program, seed)
        f(s, place)
        return None, []
    except Wrong as e:
        return str(e), s.log
    except Exception:
        return traceback.format_exc(), s.log if s else []
    finally:
        if s:
            s.close()

def main():
    verbose, names = "-v" in sys.argv, [a for a in sys.argv[1:] if not a.startswith("-")]
    chosen = [f for f in ALL if not names or f.__name__ in names]
    runs = RUNS + (MANY if "--many" in sys.argv else [])
    failed = 0
    with tempfile.TemporaryDirectory() as tmp:
        program = build(tmp, "--check" in sys.argv)
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
            jobs = {f: [(r, pool.submit(one, program, f, *r)) for r in (runs[:1] if f in ONCE else runs)] for f in chosen}
            for f, done in jobs.items():
                bad = [(r, *j.result()) for r, j in done if j.result()[0]]
                known = KNOWN.get(f.__name__)
                state = "PASS" if not bad and not known else "KNOWN" if bad and known and all(known[0] in b[1] for b in bad) else "FAIL"
                failed += state == "FAIL"
                print("%-5s %s: %s%s" % (state, f.__name__, f.__doc__, "" if state == "PASS" else
                      " (no longer happens: take it out of KNOWN)" if not bad else " (%d of %d runs)" % (len(bad), len(done))))
                if known and bad:
                    print("  (%s)" % known[1])
                for r, text, log in bad if state == "FAIL" or verbose else []:
                    print("  (seed %d, place %d) %s" % (r[0], r[1], text))
                    if verbose:
                        print("\n".join("      " + l for l in log if not l.startswith(("SRT ", "CC:"))))
    print("simulator: %d scenarios, %d errors" % (len(chosen), failed))
    return 1 if failed else 0

if __name__ == "__main__":
    sys.exit(main())
