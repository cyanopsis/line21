# Contributing to Line21

Questions and ideas go to [Discussions](https://github.com/cyanopsis/line21/discussions),
bugs to [Issues](https://github.com/cyanopsis/line21/issues). These are the rules
for changing Line21.

Line21 is a subtitle overlay box for LaserDisc players: closed captions from
the disc and SRT files, shown on a TV via SCART RGB fast blanking. Firmware
for the Raspberry Pi Pico 2 W (RP2350, board `pico2_w`), Pico SDK 2.3.1,
built with the Raspberry Pi Pico extension for VS Code. The CMake project is
named `line21`.

## Behavior

Never change how the box behaves unless the task says so. If you see an
improvement, describe it and ask first. Refactoring must not change behavior.

## Build

Use the tools installed by the Raspberry Pi Pico extension for VS Code
(SDK 2.3.1, Arm toolchain 15_2_Rel1, CMake, Ninja, picotool 2.3.1).

    cmake -G Ninja -S . -B build
    ninja -C build
    arm-none-eabi-size build/line21.elf

Output: `build/line21.uf2`.

## 1. Language

Everything in the repo is in English: code, identifiers, comments, file
names, Serial Monitor output, the web page, the TV menu and documentation.
Use US English spelling (color, gray, center, behavior).

Comments explain what the code does and why. Leave out who decided something
and when, and the history of earlier versions: that belongs in the commit
message.

## 2. Secrets

The Wi-Fi password and the web code are never written to the repo, to logs
or to the Serial Monitor, not even partly or for debugging. Never commit
`wifi_hemligt.h` or any `.uf2` file.

Never commit subtitle files from commercial films (keep them in the ignored
`provfiler/` folder). The tests use only the made-up files in `tests/data/`.

## 3. Cores and timing

- Core 0 runs sync, CC and the text stream. Put no new work on core 0 that
  can block or delay it.
- Work on core 1 is split into slices of at most about 3 ms.
- The field start runs from RAM (`__not_in_flash_func`) and must keep doing
  so. Do not move it or anything it calls back to flash.

## 4. Memory

The lowest free memory in operation is about 25 kB. The Serial Monitor shows
it as `MEMORY new lowest level …` when it drops, and `Memory: … (lowest …)`
in the status line. After every build, report `bss` from `arm-none-eabi-size`
and the change since the previous build. Say so explicitly if a change can
reduce free memory (new buffers, larger arrays, deeper call chains, more
stack).

## 5. Flash formats

Storage format B:

- the settings in two copies right after the firmware halves (`SETTINGS_COPY_A`,
  `_B`): page 0 the settings `L21B`, page 1 the Wi-Fi record `L21W`, page 2 a
  seal `L21C` with a sequence number and a CRC, written last
- the store, the last 1.5 MB: every file and fingerprint is a post `L21S` with a
  header (CRC of itself and of the data) written last; a changed post is written
  beside the old one, which is erased after. The fingerprint block (`L21I`, with
  `L21N`) is unchanged inside its post and belongs to the file's content (CRC-32
  and length). An optional record after it (`L21D`) keeps where a done side ends
  when the side after it is forgotten. It holds up to 5000 captions; Magic Sync reads it where it lies
  in flash and keeps only new captions in RAM until the next save
- every SRT file has 32 kB kept for its fingerprint, and one more 32 kB is kept
  as the spare, so that Line21 never runs out of space when it saves by itself
- a post's header can have more fields after it (`L21X`, with a CRC of their
  own): an SRT file's start times for Magic Sync lie after its data from the
  next page on, and its first and last time are in the header. An upload is
  written straight into flash as it arrives (files up to 256 kB); only logs and
  recordings use the shared buffer
- a Line21 log or CC recording makes room by deleting the oldest logs, never
  SRT files or fingerprints; while one runs, the space for its next save is kept
  from every other write except a fingerprint

Without a settings copy Line21 starts from the defaults and writes its first
copy. Settings and files must survive a firmware update. A format change must
be agreed with the maintainer first, and the power-loss tests in `tests/` must
cover it.

## 6. Warnings and version

The build has zero warnings with -Wall and -Wextra on Line21's own sources
(set in CMakeLists.txt; the SDK is not included). Fix new warnings, do not
silence them.

`LINE21_VERSION` in `version.h` is raised for every release.

## 7. CMakeLists.txt

`CMakeLists.txt` is the VS Code template from the Raspberry Pi Pico
extension. Edit it in place (sources, libraries, definitions). Do not
replace it with a variant of your own, and leave the block marked
"DO NOT EDIT" as it is.

## 8. Every change

- A commit message that says why, not only what.
- If `page.html` changed: regenerate `page.h` with `tools/page.py`, extract the
  `<script>` blocks and run `node --check` on them, and open the page once in a
  browser against `tools/mock_server.py` with no errors in the console. Then run
  `node tools/clip_check.js` against the mock server; it must say
  "no clipped text".
- `python3 tests/run_tests.py` must end with "ALL PASSED" (tests on a computer,
  with a flash simulator that cuts the power at every step).
- A test plan: what to do on the box, the expected result, and which Serial
  Monitor lines show it.
- The bss figure from section 4.

## 9. Players

Line21 must work with every NTSC player. No fixes for a single player.
Analog variation within a range is not a fault; handle the range, not the
one player.

## 10. Web page layout

New and changed parts of `page.html` follow these rules, so the page stays
consistent:

- Text outside cards (page title, section heading, note) starts 22 px from
  the screen edge; text in a list row starts 32 px from it (34 px in the
  padded cards at the top of Now, Files and a file's page).
- A list row is at least 54 px high.
- Symbols: 24 px for a status in a list (Synced, Learning), 19 px in a tinted
  32 px tile for actions and menu items, 28 px only in the file card's title.
  A status symbol sits in a 32 px column so text lines up in every list.
- Status = symbol without tile. Action or menu item = symbol in a tile.
- A row that leads to another view: black text and a chevron. Blue text only
  for an action that happens at once. Red only for removing or closing.
- A description under a row: gray, 14 px, normal weight, no period when it
  is one sentence.
- Buttons: 44 px inside a row, 50 px for a full-width button.
- Sheets: title and Done on the sheet's background, above the cards. Every
  sheet, dialog and action menu opens as a window in the middle of the screen,
  rounded all round, on the phone too; none slides up from the bottom.
- A row that folds out more figures of the same kind is called "More"; one
  that explains something is a question ("What the symbols mean").
- A row that folds out in place shows + when closed and − when open, never a
  chevron: the chevron is only for a row that opens another view or a sheet.
- The dashboard works like an app, not an information page: no explaining
  notes under headlines, statuses or buttons where the words speak for
  themselves, no counts or sort order in section headings. The Quick Start explains.
- Spend few words, as an app does: the shortest text that is still clear
  ("Side not recognized", not "This side has not been recognized yet"). A line
  under a status says what to do ("Play it from the start") rather than
  explain why.
- Call the box "Line21" in every text on the dashboard and the TV, never
  "the box" (log lines for troubleshooting may still say it). The web page is
  the "dashboard" when Line21 refers to it from outside (TV, label, setup
  network). Leave out "the" where the English stays natural.

## 11. Logs

`docs/log-guide.md` explains what a Line21 log holds and how to go from a
user's complaint to an answer. Read it before analyzing a log. A change that
alters what the log prints updates that file too.
