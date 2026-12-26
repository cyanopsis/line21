# Reading a Line21 log

How to read a Line21 log (Settings › Advanced › Log › Start log), and how to go from
a complaint to an answer. For anyone who analyzes a log.

Valid for firmware 1.0.5. When a change alters what the log prints, update this
file in the same delivery.

## 1. The file

- The log is a text file in Line21's store, listed in Files under "Logs",
  named `line21-log-<date>_<time>.txt`. The date comes from the browser when the
  log starts. If the dashboard was not open, the date and time are unknown.
- The log is split into parts of about 130 kB. A new part starts with
  `CONT from <previous file>`. The log stops by itself (`STOP`) when there is not
  enough space for the next part (`Line21 log: stopped, not enough space for the next part`), after the oldest logs from before it were deleted and space is still short. Ask the user for every part, in order.
- At about 120–155 bytes per second, one part covers 14–18 minutes
  of a film with much dialog.
- The first part starts with `#` lines:
  - a legend for the row types;
  - the **Report**, a snapshot taken when the log started.
- Every other row starts with the time in seconds since the log started.
- Secrets never appear in the log: no PIN code, no Wi-Fi password, no network
  name. Keys pressed while the TV keyboard or the network list is open are kept
  out of it.

## 2. The Report (# lines)

Read the Report first. It sets the scene.

| Line | What to check |
|---|---|
| `Line21 log, part N, Line21 <version>` | The firmware version. Compare with the latest release before blaming the user. |
| `Started …` / `Running X h Y min since power on` | A short running time with no reason means Line21 restarted: a crash or a power problem. |
| `Memory N kB free, lowest N kB` | Normal is about 24 kB lowest. Under 8 kB is a problem. |
| `Subtitles: <source>, <state>, clock …, moved …, auto start …` | The source is a file name, or CC. "moved" is the user's own timing adjustment. |
| `Disc picture …, CC … (OK/s, failed/s, run-in high %), picture sync unstable N of 10 s` | The signal quality summed up at the start. |
| `Magic Sync <setting>: <state>, n of m captions, score, speed, locked by …` | Where Magic Sync stood when the log started. |
| `Fingerprint: N captions (saved, room), side starts, step after a pause` | What Line21 has learned about the chosen file. The room is 5000, saved and new together. |
| `Look: …  Remote: n of 9 buttons. Wi-Fi: …` | The settings. The address is local (192.168.x.x). |
| `Files: N, X of Y kB used` and one row per file | The name, caption count, encoding (UTF-8 or Windows-1252), size, fingerprint and side starts. |
| `Magic Sync events (newest last)` | The latest 16 events before the log started, with their age. |

## 3. The log's own rows

| Row | Meaning |
|---|---|
| `S …` | A summary every second. See below. |
| `LINE 16A B` | The kind of signal on a VBI line (11–21) changed and stayed for 3 fields. Kinds: `-` empty, `V` white, `B` biphase (Philips code), `C` closed captions, `?` other. The field B numbering is assumed. |
| `CODE 17A 88FFFF leadin` | A new Philips code on a line. Counters such as frame numbers are logged only when the kind changes. |
| `CC found 21A` / `CC lost` | Line21 found the closed captions on a line and field, or lost them. |
| `SYNC on` / `SYNC off` | Fields came, or none came for 0.2 s. No video signal at all. |
| `PIC on` / `PIC off` | The disc picture appeared or disappeared. Off happens at a side change, a stop, the player's menus and blue screens. |
| `MARK n text` | A mark the user set on the dashboard while the log ran. Look here first: the user marks where the problem happened. |
| `CLOCK …`, `WEB …` | Line21's own actions, for example `WEB disclog on=1`. |
| `CONT from …`, `STOP` | The start of the next part, and the end of the log. |

### The S line

Example:

`1792.00 S F60 CC30 L0,1,0 D1 K1:24:00.8g V59.94,263.0 B0 G0 E0,0 U0 CCfound,30,0 H25 P60,0,0,0 Q12,6 O60,0,0,1,60`

| Field | Meaning | Normal |
|---|---|---|
| `F` | Fields per second. | 59–60 |
| `CC` | CC byte pairs read OK per second. | 29–30 with CC on the disc |
| `L` | The share of light (%) on lines 60, 140 and 220: how bright the picture is at the top, middle and bottom. | 0–30. 80–90 means an almost white picture. |
| `A:` / `B:` | The code or kind on lines 16, 17 and 18 in fields A and B. Left out when all are empty. Philips codes show which player and disc send what. | Depends on the player and the disc; often empty |
| `D` | Disc picture: 1 yes, 0 no. | |
| `K` | The clock, plus its state: `g` running, `p` paused, `s` stopped. | |
| `V` | Fields per second, and lines per field. | 59.94, 262–263 |
| `B` | Broad pulses (vertical sync). | 0–6 |
| `G` | Glitches: pulses filtered out as disturbances. | 0–3 |
| `E` | Line errors down,up: the text was drawn a line too late or too early. | 0,0 (single 1s happen) |
| `U` | Unsynced lines. | 0 |
| `CC…` | CC state (`found`, `weak`, `none`, `searching`) with reads OK,failed. When searching: `W` weak rounds,rounds; only lines 20–21 count as weak. | found,30,0 |
| `H` | Run-in high %: the CC threshold margin, set with trimmer RV1. | 15–28 |
| `P` | Fields per second whose order (A or B) was measured, restarts of the field-order flywheel, its switches after 3 disagreeing measurements, and gaps bridged: core 0 stood still more than 12 ms (mostly a flash save) while the pulses kept coming, and the alternation went on by the time instead of a restart. The second to fourth figures run on until a second is reported, so after a log save they cover the seconds the save took; the first is always one second. Without measurements the flywheel only alternates, and after a restart it guesses: half the times wrong, and then the text is drawn in the swapped fields (letters look doubled and shaky) until measurements correct it, or never without them. A swap shows as CC moving from `21A` to `21B`. | 59–60,0,0,0; at a save the fourth figure may count, the second should not |
| `Q` | Equalizing pulses and all wide (vertical sync) pulses counted in the latest field, one sample per second. Not the same as `B`, which counts only wide pulses that do not start a field. | 12,6 by the NTSC standard (expected) |
| `O` | The LM1881's odd/even output (pin 7, through transistor Q3: GP11 low in the odd field) on GP11, read at each field start. Fields where Line21 measured the order and GP11 agreed, where it disagreed, fields where the trusted GP11 changed the kind the flywheel would have drawn, whether GP11 is trusted now (1/0), and reads in the middle of the field that matched the kind drawn. GP11 is trusted after 32 fields in a row that alternate and agree; it decides the field order from then on, also right after a flash save. Lost at no alternation, 3 disagreements in a row, or lost sync. All five run on until a second is reported (unlike `P`, whose first figure is always one second), so after a log save they can be a few times 60. Trusted needs Line21's own measurement too: with `P`'s first figure near 0 GP11 is never trusted. About 30,30,0,0,30 with trusted 0 means GP11 is stuck high (check Q3 and its connection to Pico pin 15). Trusted 0 with disagreed ≈ 60 = the level is wrong way round (odd = A is assumed) or read too early; the fifth figure tells which (≈ 60 = timing, ≈ 0 = polarity). | 59–60,0,0,1,59–60 (third may count after a save; all higher after a log save) |

### The full status line (once a minute)

`Fields/s: … Memory: 24 kB (lowest 24)`

It comes every 60th second. Its *max* figures are the highest of that minute.
Its *count* figures cover the latest second only. Fields
that are not in the S line:

| Field | Meaning | Normal |
|---|---|---|
| `Fields A/B` | Fields of each kind in that second. | 30/30 |
| `CC: line 21 field A` | Where the CC was found. | |
| `Run-in/s`, `OK/s`, `Parity err/s` | CC reads in that second. | 30, 30, 0 |
| `Disc pic`, `Wi-Fi` | yes/no. | |
| `Fifo full`, `Short fields`, `Parity dev/swap` | Sync-reading problems. | 0 |
| `Late start: n (max us)` | The text stream started late. | 0 |
| `Line err dn/up … (race, ok, unsynced, start max us)` | The line-error counters. `ok` = fields drawn on the right line. | ok 60 |
| `Longest loop`, `Print` | Core 0's longest loop, and the time to print the line. | ≤ ~0.4 ms |
| `Core 1: loops, at x` | Core 1's loops per second, and where it was. | ~13 000–16 000 |
| `Slice max: start, text, build` | Core 1's longest work slice. The rule is ≤ 3 ms. | text ≤ ~3.4 ms, build ~2.1 ms |
| `Redraw max` | The time to redraw the subtitles. | 5–17 ms is OK |
| `Wi-Fi gap max` | The longest time Wi-Fi went without service. | ≤ 3.5 ms (higher only with a menu panel or a flash save) |
| `Memory: free (lowest)` | Free RAM. | about 24 kB |

### Serial Monitor rows (also in the log)

| Prefix | What |
|---|---|
| `SRT h:mm:ss.s: text` / `(empty)` | A caption from the file shown, or taken away, at that clock time. |
| `CC: text` / `CC: (empty)` | A caption line from the disc's closed captions, or the screen cleared. The time from `(empty)` to the next text is the caption timing. |
| `Clock: MAGI …` | Magic Sync's measurements. `search`, `score check`, `after-check score … median ±ms (cap, spread)`, `drift ±% over s`, `side start …`. These lines carry the exact figures. |
| `Magic Sync event: <clock> <text>` | Magic Sync's decisions, in the words the user would understand. See section 4. |
| `CLOCK question: …` | A question shown on the TV, such as restart from the beginning. |
| `CC fingerprint cleared for slot N` | Reset Magic Sync on the dashboard (event `Fingerprint cleared`). On the file in use while the automation has paused the clock (no disc picture), it is followed by `Clock: reset, starts with the disc picture`: the next Play starts at 0:00:00 and can learn the side start. |
| `Clock: ±N ms (total ±N ms), now h:mm:ss.d` | The timing moved by hand: ◀ ▶ (0.5 s, larger steps while held), the TV menu's Set clock (±1 s, ±1 min, ±1 h), or the dashboard's Timing sheet (±10 s, ±1 min; the log also has `WEB adjust ms=N`). The total is everything moved by hand since the clock was set or started. |
| `Line error: ±N line in field A/B (stream lines, late start, mid-pulse, race)` | At most 5 per second. ±1 = one line off (rare is normal). Hundreds = Line21 lost count of the lines: the sync was misread. |
| `CC fingerprint: N captions (K new), M side starts and the rate R saved` | What Magic Sync learned was written to flash: at Stop, when the picture goes, before a restart, and before a change of subtitles. `could not be saved` = a flash error. N is the whole fingerprint after the save, and K the captions from this showing that were merged in. |
| `Magic Sync: side from h:mm:ss forgotten in slot N (the captions stay)` | The user forgot a side in the file's Magic Sync menu. N is the file's place in Line21's list (the list is rebuilt at every start, so N can change). A side start learned again later is then expected, not a fault. `could not be forgotten in slot N (not saved)` = a flash error; the side is kept. |
| `Magic Sync: N start times, CC fingerprint N captions, M side starts (ms …)` | A file was chosen and its learned data loaded. Compare M with the latest save to see that nothing was lost. |
| `Magic Sync: the side from +N ms is side K` | Printed after the line above when the user has numbered a side with Edit side. The other sides are numbered in the film's order from it. |
| `Magic Sync: side from h:mm:ss is side K in slot N` | The user chose a side number on the dashboard. |
| `CC status: found / weak / none found / searching` | Changes of the CC state, with the reason. |
| `CC recording: …` | Started, saved (name, captions, bytes), no text came, the side is over, `could not be saved (not enough space / write error)`. |
| `MEMORY new lowest level N kB` | Free RAM dropped to a new low. |
| `MEMORY stack core 0 …, core 1 …; lwIP heap …, tcp pcb n of 12 (highest use); heap lowest` | The highest use of stacks and the network rose. |
| `Wi-Fi: …`, `Web: …`, `DHCPS: …` | The network, the dashboard and the phone setup network. `Web: all 4 connections busy` = too many browser connections. |
| `Firmware …`, `Settings …`, `Self test …`, `IR …`, `Panel …` | Updates, saved settings, self test, the remote, the TV menu. |
| `Learning …` | The remote is being learned. It starts by itself only with neither a remote nor a Wi-Fi network, and `Learning stopped: Line21's button was pressed` = the user chose setup with a phone. |
| `RV1 test: …` | Only while the RV1 test runs (key 5 in the Serial Monitor). |
| `Firmware: half A/B, … , new version on trial (confirmed when it runs)` | Just after an update. Followed within 10 s by `Firmware: new version confirmed after N ms`, or by `new version not confirmed (reason)` / `confirming the new version failed (N)`: then Line21 goes back to the previous firmware by itself about 17 s after the start, and the next start shows the old version. |
| `Settings: writing copy A/B failed (try N of 3)` | A flash error on the settings, tried again at once. The other copy is untouched: without `Settings saved` after try 3 only this change is lost. |
| `Settings read from flash (copy A / copy B, …)` | At start: which of the two copies was newest and whole. Without a copy (a new Line21, or after a factory reset): `No saved settings: default values`, then `Settings: first copy written` once the firmware is confirmed. |
| `Storage: N files, M fingerprints, K kB, L left over, D damaged; read in T ms` | At start: what the store holds. `left over` = an older version of a file or fingerprint whose replacement was interrupted by a power cut (normal; erased before the next write). `damaged` = a post whose CRC did not match: it is not shown. Should be 0 except after a downgrade to older firmware and back. |
| `Web: receiving NAME, N bytes [and Magic Sync data]`, then `Web: saved NAME in slot S: N captions, ENCODING. First caption (T ms): …` | An upload, written straight into flash as it arrives; nothing counts until the second line. `Web: the upload broke off; nothing of it was saved` = the connection was lost; `Web: the upload was not saved (flash error)` = a write to flash failed while it arrived (or `…the file was saved without the package's Magic Sync data` when it broke off in a package's last part). `Web: NAME was not saved (not an SRT file / the name exists / too many files / flash error)` = refused at the end. `Web: Magic Sync data from the package: restored / made for another version of the file / damaged / flash error` follows for a .l21 file. |
| `Storage: NAME got its start times for Magic Sync` | Once for an SRT file that was saved without start times. `has no start times … (not enough space to add them): upload it again` = Magic Sync cannot follow that file until it is uploaded again. `could not get its start times (write error), tried again after a restart` = a flash error; the file is unchanged. Done only while the subtitles are Off. |
| `Storage: deleted the oldest log NAME to make room` | A Line21 log or CC recording needed space (at its start, at a new part of the log, or at its save): the oldest of Line21's own logs (`line21-log-….txt`, not a renamed one) go first, one line each, only as many as needed, and none at all if deleting them all would not be enough. SRT files, fingerprints and the running log's own parts are never deleted. If the user misses a log, this line says where it went. While a log or recording runs, space for its next save (128 kB) is kept: uploads see less free space then. |
| `Storage: NAME: N start times out of time order were left out for Magic Sync` | The SRT file has captions far out of time order (more than 64 captions). Magic Sync skips those; the subtitles show as before. |
| `Panel: core 0 did not stop the text in 1 s: panel not drawn` / `not closed` | Should never appear: core 0 did not answer. The TV menu is left as it was and tried again at the next key; a sign of a hang on core 0. |

## 4. Magic Sync events

Magic Sync events in a normal session follow this order:

1. **Searching.** Line21 compares the disc's CC with the fingerprint or the file.
2. **Locked by quiet check / by fingerprint: clock moved ±x.** The first lock.
3. **Confirmed, +N fingerprint lines.** The lock was checked.
4. **Side start learned: h:mm:ss in the file (n known).**
5. **Question shown: restart? Synced after m:ss, N captions missed over S s**. On the TV:
   "Synced after m:ss. Restart?". Asked only when at least 3 SRT captions were missed from the side's
   start and the first came at least 60 s before the clock became right. Otherwise, when
   the clock moved 2 s or more at once at the start of a side, `No restart question: synced after …`
   with the same figures.

Events that point to a problem:
- `Fingerprint full: 5000 captions`. The film has more CC captions than
  Line21 keeps; later parts cannot be found by the fingerprint (the search against
  the file still works). Not expected for films up to about 4 hours.
- `Fingerprint: 1200 new captions, more are learned after the next pause or stop`.
  Line21 keeps at most 1200 new captions in memory between two saves;
  they are saved when the picture goes or the user stops. A side played for more
  than about an hour without a pause can give it. Nothing is lost that was
  already saved, and the next showing fills in the rest.
- `Lock doubtful (score …): checking, clock kept`. Fine if it is followed by
  `Clock checked … right` or `Confirmed`. Several in a row mean the wrong file,
  a damaged file, or another cut of the film.
- `No match in 10 min, Magic Sync stopped` / `Check gave no answer in 10 min`.
  Was CC found? Is it the right file for the side?
- `Side start unknown (skip)`. The user skipped, so no side start was learned.
- `Disc picture N.N s after Line21 started: the middle of a side, no side start`,
  an event with the clock at 0:00:00. Line21 was switched on or updated
  while the disc played. It happens before any log can be started, so look for it
  in the report's `Magic Sync events` (the newest 16). The clock starts at 0 and
  Magic Sync must search. At the confirmation comes `Line21 started in the middle
  of a side: no side start learned`, or `Started in the middle of a known side …`
  when the place lies in a part of a known side that was followed before; after a
  pause before the first lock it can be `Side start unknown (…)` instead. No side
  start is learned and no restart is offered. Expected, not a fault. A player that stood paused when Line21 started still gives one:
  its picture comes later than 10 s.
- `Clock: long gap before Magic Sync had confirmed the clock: a move after it is
  no side start`. The picture was gone more than 15 s and Magic Sync had
  not confirmed the clock since it last started over (the clock started or was
  set, a file was chosen, Magic Sync was switched on, or a gap came while it
  searched), or the clock was moved 2.5 s or more by hand after the confirmation.
  The first lock after the gap moves the clock a lot, but that says nothing about
  a new side. A known
  side start found exactly at the picture (`Found at a candidate: a known side
  start`) still counts; `the start of the file` then only gives the place. Any
  other lock after such a gap (fingerprint, quiet check, search)
  gives `Known side recognized: started at h:mm:ss.d (±N ms)` when the side would
  have started at the picture within 2 s of a known start (typical: the file
  chosen again, then the side played from its start). Only the side is set: the
  saved start is not adjusted and no restart is offered. The dashboard's row for a side it cannot place is
  `Side not recognized` / `Play it from the start`, shown only while the disc
  plays. A new side start is not learned after such a gap: it is learned the next
  time the side is seen from its start. The row does not come when Magic Sync had
  confirmed the place before the picture went away and only the file was chosen
  again, the subtitles were off or the clock was reset since: then the place
  before and after the gap decide, and a new side start is learned as usual.
- `Clock: the film went on where it was before the picture went away: no side
  start`. After a choice of file in a pause, the confirmed place shows that it was
  a pause and not a new side. Expected, not a fault.
- `Still on the side that started at h:mm:ss`. The file was chosen again (or the
  clock reset) in the middle of a side and the film went on where it was, so
  the side goes on being followed. Without it the row `Side not recognized` stays.
- `Adjusted by hand: Magic Sync waits …`. The user moved the timing themselves.
- `Side forgotten: h:mm:ss`. The user forgot that side of the chosen file
  on the dashboard; the next `Side start learned` for it is expected.
- `The film is synced: no side start learned at h:mm:ss` / `That side is synced: no side
  start learned at h:mm:ss`. What is done stays done: a synced film, or a
  place inside a Done side (the last known side only up to where it was followed),
  learns no new start; the side that holds the place counts as the one playing.
  A real new side here means the film or side was wrongly done (Forget or Reset Magic
  Sync is the way back).
- `MAGI done side: start adjusted …` + event `Saved side start adjusted …`. A Done
  side was seen from its start 0.3–2 s off (a known start only matches within 2 s); the saved
  start moves a quarter of it, as for other sides.
- `MAGI done side: start kept …` (rare). The move above was undone
  because a side (or the whole film) would have stopped being Done: Files never changes
  because of a start's small move. `MAGI side start kept (a done side next to it)` is the
  same for a side that is not Done next to one that is.
- `Clock: MAGI rate … kept (a side is done; drift suggests …)` (Serial line, once per
  chosen file). Once a side is Done the file's speed no longer changes. A
  clear drift here means the speed learned first was wrong.
- `What was learned about the file left could not be saved`. A flash
  error when the user changed subtitles: what Magic Sync learned since the last save is lost.
- When the side list is full (8), the oldest side that is not Done makes room.
- `Side from h:mm:ss numbered: side K`. The user gave a side of the chosen
  file its number with Edit side. It changes no timing.

The after-check `median` should stay within about ±300 ms. A `drift` around 0.00 % means the file's speed is right. A clear drift
ends in the event `The file drifts: speed set to …` (a file timed for another
frame rate, for example).

## 5. From complaint to answer

Start with the Report and any MARK rows. Then look at the time the user names.

| The user says | Look at | Typical cause |
|---|---|---|
| Subtitles flicker, jump or vanish | `E`, `G`, `U` in S; `Line error` rows; `L` (brightness) at the same time | Sync misread. Hundreds of line errors with L ~90 = a bright scene fooling the sync slicer (the LM1881 slices at a fixed level). |
| No subtitles at all | `D`, `PIC`, `SYNC`; the Report's source and `hidden` | No disc picture, source Off, hidden by the user, the clock stopped. |
| CC not shown or garbled | `CC…` in S, `H`, `CC status`, `LINE 21A C` | No CC on the disc (`none found`), RV1 off (`H` low, `weak`), CC on another line or field. |
| Text doubled and shaky, from a flash save until the next one | `CC found 21A`/`21B`; `P` in S at the save | The fields were swapped: the flywheel restarted after the save paused core 0 and guessed, and the field order was not measured (`P` low) to correct it. A save is normally bridged, so a restart in `P` at a save is a fault. `O` should show trusted 1: then the field order comes from the LM1881. |
| Subtitles early or late | `K` vs `SRT`/`CC` rows; `Clock: MAGI after-check median`; Magic Sync events | A wrong lock, a missing side start, the file's speed. Compare when a caption's `CC:` text appears with its `SRT` row. |
| Magic Sync never gets green | The events (`Searching` → ?); the CC state; the score in `Clock: MAGI search` | No CC, the wrong file, too little dialog yet (about 2 minutes are needed). |
| Questions or restarts at a side change | `PIC off/on` and the time between; side-start events | The time without a picture at a side change differs between players, and can be about 30 s when the disc is turned by hand. |
| The dashboard is slow or loses contact | `Wi-Fi gap max`, `Web: all 4 connections busy`, `MEMORY … tcp pcb` | Core 1 busy (panel, flash save), too many tabs, a weak network. |
| Line21 restarted or froze | `Running … since power on`; a jump or a stop in the times; `MEMORY new lowest level` | Power, memory, a crash. Ask for a log from power-on. |
| Something specific to their player | `LINE`/`CODE` rows and `A:`/`B:` in S; `V` lines per field; `B` | Other players send other codes and slightly different timing. Handle the range, never one player ([CONTRIBUTING.md](../CONTRIBUTING.md), section 9). |

## 6. Working with a log

- Count the rows per prefix, and the bytes per prefix: it shows what dominates.
- Grep for `Line error`, `Magic Sync event`, `MEMORY`, `PIC `, `MARK`, `CC status`
  and `Clock: MAGI after-check` first. Then read around the times they point to.
- Line up `CC:` and `SRT` rows to judge the timing by eye.
- Join the parts in order before counting. Each part starts with a `#` legend.
- Write findings with the film time (`K`) and the log time, so the user can find
  the place on the disc.
