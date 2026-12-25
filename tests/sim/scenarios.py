#!/usr/bin/env python3
"""What a user does with the player, and what Line21 must make of it. Runs on the simulator (README.md).

    python3 tests/sim/scenarios.py [-v] [--check] [--many] [name ...]

-v: what Line21 printed in the runs that went wrong. --check: with gcc's memory and overflow checks. --many: 24 runs of each.

The film is tests/data/synthetic: the captions in the SRT file come FILE_LATE ms after the disc's, give or take 0.3 s.
Every scenario runs for several seeds and places. KNOWN: a fault that is known and not corrected; the run fails if it stops
happening (then take it out of the list), as in tests/files_power_test.c.
"""
import concurrent.futures
import os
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
       from_the_start_again, bad_cc, player_off, real_session, dashboard]
# scenario name: (text the error must hold, what is wrong)
KNOWN = {
    "turned_at_the_end": ("side starts learned", "side 2 starts within GAP_SIDE_MS of where side 1 ended, so the clock is right without a larger move, "
                          "and only such a move makes player.c learn a side start: both sides are taken for one"),
    "middle_start_paused": ("side starts learned", "the picture comes later than BOOT_PICTURE_US after Line21 started, so the place where "
                            "the player was paused is taken for the start of a side"),
    "skip_then_pause": ("side starts learned", "magic_placed holds over a skip, so the place of the pause is taken for the start of a side"),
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
