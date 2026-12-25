#!/usr/bin/env python3
"""A person who watches a film: turns on the player, chooses the subtitles on the dashboard, turns the disc, pauses, skips.

    python3 tests/sim/viewer.py [-v] [--runs N] [--check] [case ...]     the cases, each for N persons (3)
    python3 tests/sim/viewer.py --live FOLDER                            to be the viewer yourself: see live()

The person knows only what a person knows: what the TV shows, the player's front and the dashboard (class Person). How fast they
are, and how often they pause or press the wrong button, differs from person to person (the seed). Meanwhile Judge compares the
subtitle on the TV with the one that belongs to the film's place, which the person cannot do for a whole evening.

The result is a report, not a proof: for each case how much of the film had the right subtitle and the longest time without it.
A case fails when that time is longer than LONGEST_WRONG. A side start that is not one of the film's is marked with !.
"""
import concurrent.futures
import json
import os
import random
import re
import sys
import tempfile
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sim import DATA, Sim, build

FILE_LATE = 12.5                # s: the made-up SRT file is for another release of the film
SIDES = (0, 2400, 4800)         # s: where the sides start in the film
CHAPTER = 300                   # s: a chapter mark this often
SLACK = 1.0                     # s: a subtitle this early or late does not disturb
LONGEST_WRONG = 420             # s

class Judge:
    """Knows the film. Looks at the TV once a second."""
    def __init__(self, sim):
        self.sim, self.right, self.wrong, self.longest, self.since, self.length, self.asked = sim, 0, 0, 0, None, 0, False
        self.subs = []
        with open(os.path.join(DATA, "synthetic.srt"), encoding="utf-8") as f:
            for block in f.read().split("\n\n"):
                rows = block.strip().split("\n")
                if len(rows) > 2:
                    a, b = (sum(float(x) * k for x, k in zip(t.replace(",", ".").split(":"), (3600, 60, 1))) for t in rows[1].split(" --> "))
                    self.subs.append((a - FILE_LATE, b - FILE_LATE, self.plain(" ".join(rows[2:]))))
        self.spots = []                     # (evening s, seconds without the right subtitle)

    @staticmethod
    def plain(text):
        return re.sub(r"<[^>]*>|\{[^}]*\}|\s", "", text)

    def second(self):
        look = self.sim.look()
        if look["tv"] != "the film" or look["box"] or not self.asked:
            return                          # nothing to read, or no subtitles chosen
        film = self.sim.state()["film"] / 1000
        near = [s for s in self.subs if s[0] < film + SLACK and s[1] > film - SLACK]
        shown = self.plain(" ".join(look["subtitle"]))
        if shown:
            ok = any(shown == s[2] for s in near)
        else:                               # an empty place between two subtitles
            ok = not any(s[0] < film - SLACK and s[1] > film + SLACK for s in near)
            if ok and self.since is not None and not near:
                self.wrong += 1; self.length += 1      # nobody speaks: says nothing about whether it is right again
                return
        if ok and (shown or self.since is None):
            if self.since is not None:
                self.end_wrong()
            self.right += 1
        else:
            self.wrong += 1
            if self.since is None:
                self.since, self.length = look["t"], 0
            self.length += 1                # seconds of film, so that a pause does not count

    def end_wrong(self):
        self.longest = max(self.longest, self.length)
        if self.length >= 5:
            self.spots.append((self.since, self.length))
        self.since = None

class Person:
    """The hands and eyes. Every button is one of the player's front or of the dashboard."""
    def __init__(self, sim, judge, seed):
        self.sim, self.judge, self.r, self.story = sim, judge, random.Random(seed), []
        self.reaction = self.r.uniform(0.6, 2.5)      # s from what they see to the press
        self.restless = self.r.uniform(0, 1)          # how often they pause, skip and press wrong

    def note(self, text):
        t = self.sim.state()["t"]
        self.story.append("%d:%02d:%02d %s" % (t // 3600, t // 60 % 60, t % 60, text))

    # ---- time and eyes ----
    def wait(self, a, b=None):
        for _ in range(max(1, round(a if b is None else self.r.uniform(a, b)))):
            self.sim.run(1)
            self.judge.second()

    def sees(self, what, at_most):
        """Watches until the TV shows it."""
        for _ in range(int(at_most)):
            if self.sim.look()["tv"].startswith(what):
                self.sim.run(self.reaction)
                return True
            self.wait(1)
        self.note("never saw %s" % what)
        return False

    # ---- the player's front ----
    def press(self, button, value=""):
        self.note("%s %s" % (button, value))
        try:
            self.sim.do(button, value)
        except RuntimeError:
            self.note("  nothing happens")

    def play(self):
        self.press("play")
        if not self.sees("the film", 30):
            self.press("play"); self.sees("the film", 30)

    def skip(self, chapters):
        """The skip button, once for each chapter. Back goes to the start of this chapter first, as on a CD."""
        for _ in range(abs(chapters)):
            s = self.sim.state()
            at = s["film"] / 1000 - SIDES[s["side"] - 1]
            to = (at // CHAPTER + 1) * CHAPTER if chapters > 0 else (at - 3) // CHAPTER * CHAPTER
            self.press("skip", "%.0f" % (max(to, 0) - at))
            self.wait(4, 7)

    def turn_the_disc(self, side):
        """Out of the chair, the tray out, the disc turned or changed, the tray in, play. 29 to 33 s without a picture have been
        measured, about 12 of them the player's own: the rest is the person. Some are slower."""
        self.note("gets up")
        self.wait(5, 15)
        if self.sim.look()["tv"] not in ("STOP", "black"):
            self.press("stop")
        self.wait(8, 35)
        self.press("side", side)
        self.wait(1, 4)
        self.play()

    # ---- the dashboard ----
    def web(self, path):
        if not self.sim.cookie:
            self.sim.login()
        status, text = self.sim.http(path, b"")
        self.note("dashboard %s%s" % (path, "" if status == 200 else ": %d %s" % (status, text)))

    def choose_the_film(self):
        self.web("/control?cmd=source&slot=0")
        self.judge.asked = True

    def files_page(self):
        """What the file's page says: the side starts in the film's time, and whether the film is done."""
        if not self.sim.cookie:
            self.sim.login()
        s = json.loads(self.sim.http("/sides?slot=0")[1])
        return [x["start"] / 1000 - FILE_LATE for x in s["sides"]], s["done"]

    # ---- a while in the chair ----
    def watch(self, minutes=None):
        """Watches for some minutes, or until the side is over (None). A restless person does other things meanwhile."""
        left = minutes * 60 if minutes else 1e9
        while left > 0:
            for _ in range(max(1, int(min(left, self.r.uniform(240, 1500) / (0.4 + self.restless))))):
                self.wait(1)
                left -= 1
                if self.sim.look()["tv"] != "the film":
                    if not self.sim.look()["tv"].startswith(("END", "black", "STOP")):
                        self.note("a surprise: the TV shows " + self.sim.look()["tv"])
                    # the side is over: most wait until the player has stopped by itself
                    self.sees("STOP", 60)
                    return
            if left <= 0:
                return
            what = self.r.choices(("pause", "long pause", "back", "forward", "wrong button"), (5, 2, 2, 1, 1))[0]
            if what in ("pause", "long pause"):
                self.press("play"); self.wait(*((10, 200) if what == "pause" else (300, 2400)))
                self.play()
            elif what == "back":
                self.skip(-1)
            elif what == "forward":                   # too far: back again
                self.skip(1); self.wait(5, 40); self.skip(-2)
            else:                                     # pressed play when it played, and again at once
                self.press("play"); self.wait(1, 3); self.play()

# ---- the cases ----
def whole_film(p):
    """The film from the start to the end, the disc turned in between"""
    p.wait(20, 60); p.choose_the_film(); p.wait(3, 20)
    p.play()
    for side in range(1, len(SIDES) + 1):
        if side > 1:
            p.turn_the_disc(side)
        p.watch()

def chosen_late(p):
    """The film starts, and the subtitles are chosen a few minutes later"""
    p.wait(20, 60); p.play()
    p.wait(60, 400); p.choose_the_film()
    p.watch(); p.turn_the_disc(2); p.watch(20)

def middle_of_a_side(p):
    """Goes on where they stopped another evening: skips to the middle of a side, and then on to the end"""
    p.wait(20, 60); p.choose_the_film(); p.play()
    p.wait(3, 15); p.skip(p.r.randint(2, 6))
    p.watch(); p.turn_the_disc(2); p.watch(); p.turn_the_disc(3); p.watch(15)

def already_playing(p):
    """Line21 is turned on when the film has played for a while"""
    p.sim.do("playing", SIDES[1] + p.r.uniform(200, 1500))
    p.wait(20, 60); p.choose_the_film()
    p.watch(); p.turn_the_disc(3); p.watch(20)

def later_side_first(p):
    """Starts with side 2, from its start"""
    p.sim.do("side", 2)
    p.wait(20, 60); p.choose_the_film(); p.wait(3, 20); p.play()
    p.watch(); p.turn_the_disc(3); p.watch(20)

def two_evenings(p):
    """Side 1 one evening, everything off, side 2 and 3 the next one"""
    p.wait(20, 60); p.choose_the_film(); p.wait(3, 20); p.play()
    p.watch()
    p.press("power", 0); p.wait(20); p.note("the next evening")
    p.sim.restart(); p.judge.asked = False
    p.press("power", 1); p.sim.do("side", 2)
    p.wait(20, 60); p.choose_the_film(); p.play()
    p.watch(); p.turn_the_disc(3); p.watch(20)

def interrupted(p):
    """Stops in the middle, plays again from the start of the side and skips to where they were"""
    p.wait(20, 60); p.choose_the_film(); p.wait(3, 20); p.play()
    minutes = p.r.uniform(12, 30)
    p.watch(minutes)
    p.press("stop"); p.wait(60, 1800); p.play()
    p.wait(3, 15); p.skip(int(minutes * 60 // CHAPTER))
    p.watch(); p.turn_the_disc(2); p.watch(20)

CASES = [whole_film, chosen_late, middle_of_a_side, already_playing, later_side_first, two_evenings, interrupted]

def one(program, case, seed):
    sim = None
    try:
        sim = Sim(program, sides=" ".join(map(str, SIDES)), seed=seed)
        sim.upload(os.path.join(DATA, "synthetic.srt"), "film.srt")
        judge = Judge(sim)
        p = Person(sim, judge, seed)
        case(p)
        if judge.since is not None:
            judge.end_wrong()
        sim.do("stop"); sim.run(5)
        starts, done = p.files_page()
        return dict(case=case, seed=seed, right=judge.right, wrong=judge.wrong, longest=judge.longest, starts=starts,
                    done=done, spots=judge.spots, story=p.story, log=sim.log)
    except Exception:
        return dict(case=case, seed=seed, error=traceback.format_exc())
    finally:
        if sim:
            sim.close()

def live(folder):
    """Someone else is the viewer, one line at a time, as long as they like. Write commands to FOLDER/in and read FOLDER/out:

    look | wait S | play | stop | skip N (chapters, back with -) | turn N (the disc to side N) | power 0 or 1 | choose (the film's
    subtitles) | remote N (a button of Line21's remote, web.c) | web PATH (GET from the dashboard) | tv (a picture: FOLDER/tv.ppm) |
    end (closes, and only then says what was right)
    """
    os.makedirs(folder, exist_ok=True)
    pipe = os.path.join(folder, "in")
    if not os.path.exists(pipe):
        os.mkfifo(pipe)
    with tempfile.TemporaryDirectory() as tmp, open(os.path.join(folder, "out"), "w", encoding="utf-8", buffering=1) as out:
        sim = Sim(build(tmp), sides=" ".join(map(str, SIDES)), seed=random.randrange(1, 1 << 30))
        try:
            sim.upload(os.path.join(DATA, "synthetic.srt"), "film.srt")
            p = Person(sim, Judge(sim), 0)
            out.write("ready\n")
            while True:
                with open(pipe, encoding="utf-8") as f:
                    lines = f.read().splitlines()
                for line in lines:
                    word, _, value = line.strip().partition(" ")
                    if word == "end":
                        if p.judge.since is not None:
                            p.judge.end_wrong()
                        out.write("%s\nside starts %s\n" % ("\n".join("%s without the right subtitle for %d s" % (clock(t), n)
                                                             for t, n in p.judge.spots) or "always right", [clock(max(0, x)) for x in p.files_page()[0]]))
                        return
                    said = len(p.story)
                    try:
                        if word == "wait":
                            p.wait(float(value))
                        elif word == "skip":
                            p.skip(int(value))
                        elif word == "turn":
                            p.press("stop"); p.wait(20); p.press("side", int(value))
                        elif word == "choose":
                            p.choose_the_film()
                        elif word == "remote":
                            p.web("/control?cmd=key&k=" + value)
                        elif word == "web":
                            out.write("%d %s\n" % sim.http(value))
                        elif word == "tv":
                            sim.do("tv", os.path.join(folder, "tv.ppm"))
                        elif word in ("play", "stop", "power"):
                            p.press(word, value); p.wait(1)
                        elif word != "look":
                            out.write("no such command: %s\n" % word)
                    except (RuntimeError, ValueError) as e:
                        out.write("%s\n" % e)
                    look = sim.look()
                    out.write("".join(x + "\n" for x in p.story[said:]) + "> %s  TV: %s%s | %s | dot %s\n" % (
                        clock(look["t"]), look["tv"], " + a message from Line21" if look["box"] else "", " / ".join(look["subtitle"]), look["dot"]))
        finally:
            sim.close()

def clock(t):
    return "%d:%02d:%02d" % (t // 3600, t // 60 % 60, t % 60)

def main():
    a = sys.argv[1:]
    if "--live" in a:
        live(a[a.index("--live") + 1])
        return 0
    runs = int(a[a.index("--runs") + 1]) if "--runs" in a else 3
    names = [x for x in a if not x.startswith("-") and not x.isdigit()]
    failed = 0
    with tempfile.TemporaryDirectory() as tmp:
        program = build(tmp, "--check" in a)
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
            jobs = [pool.submit(one, program, c, seed) for c in CASES if not names or c.__name__ in names for seed in range(1, runs + 1)]
            last = None
            for j in jobs:
                r = j.result()
                if r["case"] is not last:
                    last = r["case"]
                    print("%s: %s" % (last.__name__, last.__doc__))
                if "error" in r:
                    failed += 1
                    print("  person %d  FAIL\n%s" % (r["seed"], r["error"]))
                    continue
                bad = r["longest"] > LONGEST_WRONG
                failed += bad
                print("  person %d  %s  %3.0f min of film, right subtitle %5.1f %%, longest without %3.0f s, sides known from %s%s" % (
                    r["seed"], "FAIL" if bad else "ok  ", (r["right"] + r["wrong"]) / 60, 100 * r["right"] / max(1, r["right"] + r["wrong"]),
                    r["longest"], ", ".join(clock(max(0, s)) + ("" if min(abs(s - x) for x in SIDES) < 2 else "!") for s in r["starts"]) or "none", ", film done" if r["done"] else ""))
                if "-v" in a:
                    print("".join("      %s\n" % l for l in r["story"]) +
                          "".join("      %s without the right subtitle for %.0f s\n" % (clock(t), n) for t, n in r["spots"]), end="")
    print("viewer: %d evenings, %d failed" % (len(jobs), failed))
    return 1 if failed else 0

if __name__ == "__main__":
    sys.exit(main())
