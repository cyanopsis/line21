# The simulator

Runs Line21 on a computer: the firmware's own source files, a made-up LaserDisc
player with a made-up film, and the TV as a picture. Time is its own, so an hour
of film takes less than a second. Needs gcc and Python 3 on Linux, nothing else.

    python3 tests/sim/scenarios.py            what a user does with the player, checked
    python3 tests/sim/scenarios.py -v skips   one scenario, with what Line21 printed
    python3 tests/sim/scenarios.py --many     24 runs of each instead of 4
    python3 tests/sim/scenarios.py --check    with gcc's memory and overflow checks

`python3 tests/run_tests.py` runs the scenarios too.

## What is real and what is made up

| Part | In the simulator |
|---|---|
| Clock, Magic Sync, files, settings, menu, text, dashboard, CC decoding, Line21 log | the firmware's files, unchanged |
| The disc picture, CC status and status dot in `line21.c` | cut out of `line21.c` when the simulator is built (`build.py`), so they cannot differ |
| The rest of `line21.c` (order of work on the cores, messages, drawing order) | written again in `sim.c`, shorter |
| Flash | `tests/flash_sim.c` |
| Network | the computer's own sockets, only from the same computer |
| Player and disc | made up, `sim_deck.c`; its times are settings, each a range as seen in the logs of a real player |
| Wi-Fi, remote control, LED, button, firmware update | always "well", or not there |

It says nothing about: picture and sync on the TV, reading CC out of the video
signal, Wi-Fi, free memory, and whether the work fits in time on the Pico. Those
are tested on the box.

## Files

- `build.py`: builds the program with gcc. `sim.c`: Line21's surroundings and the
  commands. `sim_deck.c`: player and disc. `sim_net.c`: sockets. `stubs/`: what
  the Pico SDK and lwIP would give.
- `sim.py`: starts and steers the simulator from Python. `scenarios.py`: the tests.
- `viewer.py`: a person who watches a film and knows only what the TV, the player
  and the dashboard show. Whole evenings: from the start to the end, from the
  middle of a side, a later side first, over two evenings, interrupted. Not part of
  `run_tests.py`: it gives a report. With `--live` you are the viewer yourself.

## Commands

The program reads a command per line and answers `@ok`, `@no` or `@{...}`; other
lines are what Line21 prints on the Serial Monitor.

| Command | |
|---|---|
| `disc FILE`, `sides 0 3600` | the film's captions (SRT), and where its sides start (s) |
| `play` (pauses when it plays: one button), `pause`, `stop`, `skip S`, `scan 1` or `-1`, `side N`, `power 0` or `1` | the player; `skip` moves S seconds |
| `playing S`, `paused S` | the disc already plays or stands, S seconds into the film |
| `set NAME VALUE`, `set NAME FROM TO` | a setting of the player; with two values it takes a new one between them each time. Before the player reacts to a button (s): `press` (pause), `stop`, `resume`, `skip`. How long it takes (s): `start`, `search`, `tail` (black after a side, on some discs), `offsync`. The film: `overlap` (s the picture runs on past the next side's start), `step` (ms further on after a pause longer than 5 s), `begin` (ms into the side at the first picture). Scan: `scanspeed`, `cav 1` (the picture stays). The share of bad caption lines: `ccbad`, `cclost`. `seed` |
| `source N`, `key N` | Line21: choose a file (-1 CC, -2 off), press a button on the remote |
| `run S`, `speed X` | let S seconds pass at once; let time go by itself, X times as fast as in life |
| `state`, `look`, `tv FILE`, `flash FILE` | the state as JSON, what a person sees as JSON, the TV picture (.ppm), the flash |

## A new scenario

Turn a fault from a log into a scenario before it is corrected: it must fail
first. A fault that is left as it is goes into `KNOWN` with the reason. Never use
captions from a commercial film: the film is `tests/data/synthetic-cc.srt`.
