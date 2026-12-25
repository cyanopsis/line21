# Tools

Tools that run on a computer, not on the box.

## Generators (needed for building)

- `page.py`: page.html → page.h. Run it every time the web page changes:
  `python tools/page.py page.html page.h`
- `font.py`: fonts → font.h. Only needed to change the fonts. Three families in
  two sizes (Normal, Small): Modern = DejaVu Sans Condensed Bold (read from the
  system, a Linux path: Debian/Ubuntu package fonts-dejavu-extra), Teletext =
  Bedstead (`fonts/bedstead.c`, CC0, `fonts/bedstead-COPYING.txt`) and VCR =
  VT323 (`fonts/VT323-Regular.ttf`, SIL Open Font License 1.1,
  `fonts/VT323-OFL.txt`). Characters a family lacks are taken from DejaVu.
  Needs Pillow and fontTools: `python tools/font.py font.h`
- `style_preview.py`: font.h → the `.pvNN` CSS rules in page.html, pictures of
  "Preview" and "on TV" in the TV's own fonts for the Subtitle style preview.
  Run it after font.h changes and paste its output over the old rules.
  Needs Pillow: `python tools/style_preview.py font.h`
- `mock_server.py`: a stand-in for Line21's web server with made-up files and
  status, so the dashboard can be opened and tested without the box:
  `python3 tools/mock_server.py 8980 ['key=json,...']`, e.g. `'state="paused"'`.
- `clip_check.js`: opens every view of the dashboard on the mock, with the page's
  fonts and with Segoe UI's line height, and lists text cut at the top or bottom.
  Needs Playwright: `node tools/clip_check.js 8980`

## Serial log

- `serial_log.py`: records the box's USB serial output to `logs/<date>_<time>.txt`
  with the computer's time on every line, and shows it in the terminal. Use it
  instead of the Serial Monitor in VS Code during tests (close the Serial
  Monitor first: only one program can open the port). Finds the Pico by
  itself and reconnects after a restart. Type a note and press Enter to mark
  the log. Needs pyserial: `python -m pip install pyserial`.
  `logs/` is never committed: logs can hold caption text from commercial films.

## Analysis and simulation (Python)

- `srt_sync.py` + `srtlib.py`: syncs an SRT file against a CC log (needs numpy).
- `magic_sync_sim.py`: simulation of Magic Sync (needs numpy).
- `l21_dump.py`: shows what a Magic Sync package (.l21) holds as text: side starts,
  rate, and every caption in the fingerprint with the subtitle at that time.
- `pio_sync_test.py`: simulation of sync.pio, text_line.pio and vbi.

## Test programs (C, run on a computer against the firmware source)

- `cc_test.c`, `srt_test.c`, `ir_test.c`, `biphase_test.c`, `parity_test.c`,
  `magic_test.c`
- `python3 tests/run_tests.py` builds and runs `cc_test`,
  `parity_test`, `biphase_test`, `ir_test`, `srt_test` and `magic_test` (on the
  made-up films in `tests/data`) together with the flash power-loss tests in
  `tests/`, and answers with one exit code. Each of them returns non-zero on
  an error.

## The simulator

`tests/sim`: the firmware's own modules on a computer, against a made-up LaserDisc
player and TV. `tests/run_tests.py` runs its scenarios. See `tests/sim/README.md`.

## Test data

Several tools take CC logs and SRT files as arguments. Those files come from
commercial films and belong in `provfiler/`, which is never committed.
`tests/data` holds made-up films instead (`make_synthetic.py` makes them).
