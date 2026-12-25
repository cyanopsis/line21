"""Drives the simulator from Python: starts it, presses the player's buttons, calls the dashboard's web server, and waits for
what should happen. See README.md. Example (from the repo's top folder):

    import sys; sys.path.insert(0, "tests/sim")
    from sim import Sim, build
    s = Sim(build("/tmp/sim"))
    s.upload("tests/data/synthetic.srt", "film.srt"); s.source(0); s.do("play"); s.run(300); print(s.state())
"""
import json
import os
import subprocess
import tempfile
import urllib.error
import urllib.request

import build as builder

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DATA = os.path.join(ROOT, "tests", "data")

def build(folder, check=False):
    program, output = builder.build(folder, check)
    if not program:
        raise RuntimeError("the simulator does not build\n" + output)
    return program

class Sim:
    def __init__(self, program, disc=os.path.join(DATA, "synthetic-cc.srt"), sides="0", seed=1, port=0):
        self.program, self.disc, self.sides, self.seed, self.port_wanted = program, disc, sides, seed, port
        self.tmp = tempfile.TemporaryDirectory()
        self.flash = os.path.join(self.tmp.name, "flash.bin")
        self.log = []                       # everything Line21 has printed (the Serial Monitor)
        self.settings = {}                  # set() of the player, kept over a restart of Line21
        self._start([])

    def _start(self, extra):
        self.p = subprocess.Popen([self.program, "--seed", str(self.seed), "--port", str(self.port_wanted)] + extra,
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, encoding="utf-8", errors="replace")
        hello = json.loads(self._answer())
        self.port, self.pin, self.cookie = hello["port"], hello["pin"], ""
        self.do("disc", self.disc)
        self.do("sides", self.sides)
        for k, v in self.settings.items():
            self.do("set", "%s %s" % (k, v))

    def _answer(self):
        while True:
            line = self.p.stdout.readline()
            if not line:
                raise RuntimeError("the simulator stopped (exit code %s)\n%s" % (self.p.wait(), "\n".join(self.log[-15:])))
            if line.startswith("@"):
                return line[1:].strip()
            self.log.append(line.rstrip("\n"))

    def _send(self, line):
        try:
            self.p.stdin.write(line + "\n")
            self.p.stdin.flush()
        except BrokenPipeError:
            pass                            # _answer says why
        return self._answer()

    def do(self, command, value=""):
        """A command of the simulator: play, pause, stop, skip, scan, side, power, playing, key ..."""
        if self._send("%s %s" % (command, value)) != "ok":
            raise RuntimeError("the simulator refused: %s %s" % (command, value))

    def set(self, name, value):
        self.settings[name] = value
        self.do("set", "%s %s" % (name, value))

    def state(self):
        return json.loads(self._send("state"))

    def look(self):
        """What a person sees on the TV: the player's picture in words, the subtitle's rows, Line21's dot."""
        return json.loads(self._send("look"))

    def run(self, seconds):
        self.do("run", seconds)

    def until(self, test, seconds, step=1.0):
        """Runs until test(state) is true: the seconds it took, or None if it did not happen in time."""
        t0 = self.state()["t"]
        while True:
            s = self.state()
            if test(s):
                return s["t"] - t0
            if s["t"] - t0 >= seconds:
                return None
            self.run(step)

    def source(self, slot):
        self.do("source", slot)

    def restart(self, off_seconds=0):
        """Line21 loses its power and starts again with what is in its flash. The player goes on by itself meanwhile."""
        s = self.state()
        self.do("flash", self.flash)
        self.close()
        self._start(["--flash", self.flash])
        self.do("side", s["side"])
        if s["deck"] == "play":
            self.do("playing", s["film"] / 1000 + off_seconds)
        elif s["deck"] == "pause":
            self.do("paused", s["film"] / 1000)
        elif s["deck"] == "off":
            self.do("power", 0)

    def close(self):
        if self.p.poll() is None:
            self.p.stdin.close()
            self.p.wait(10)
        self.p.stdout.close()

    # ---- the dashboard's web server ----
    def http(self, path, body=None):
        """GET, or POST with a body. Returns (status, text)."""
        r = urllib.request.Request("http://127.0.0.1:%d%s" % (self.port, path), data=body, method="GET" if body is None else "POST",
                                   headers={"Host": "line21", "X-Line21": "1", "Cookie": self.cookie})
        try:
            with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(r, timeout=10) as a:
                if a.headers.get("Set-Cookie"):
                    self.cookie = a.headers["Set-Cookie"].split(";")[0]
                return a.status, a.read().decode("utf-8")
        except urllib.error.HTTPError as e:
            return e.code, e.read().decode("utf-8", "replace")

    def login(self):
        status, text = self.http("/login?code=" + self.pin, b"")
        if status != 200:
            raise RuntimeError("login: %d %s" % (status, text))

    def upload(self, file, name):
        if not self.cookie:
            self.login()
        with open(file, "rb") as f:
            status, text = self.http("/upload?replace=0&name=" + name, f.read())
        if status != 200:
            raise RuntimeError("upload: %d %s" % (status, text))
