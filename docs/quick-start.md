<picture>
  <source media="(prefers-color-scheme: dark)" srcset="images/line21_logo_dark.svg">
  <img src="images/line21_logo_light.svg" alt="Line21" width="240">
</picture>

# Quick Start

From cables to your first film with subtitles, with a Line21 that is already
built and has its firmware.

## What you need

- A LaserDisc player with composite video and stereo RCA outputs
- An NTSC disc, with closed captions for CC and Magic Sync (PAL discs have not
  been tested)
- A TV with a SCART input that accepts RGB
- An RCA cable (video + stereo audio)
- A SCART cable, fully wired (21 pins, with RGB)
- A 5 V USB power supply and a micro-USB cable
- A phone or computer on your Wi-Fi network
- Optional: an SRT file with subtitles for your film
- Optional: an IR remote with at least six free buttons
  ([which remotes work](bom.md#to-connect-it))

## 1. Connect

<p align="center"><img src="images/quick-start/connections.svg" alt="The LaserDisc player connects to Line21 with an RCA cable, Line21 connects to the TV with a SCART cable, and a USB power supply powers Line21." width="720"></p>

| Line21 | Connect to |
|---|---|
| Yellow RCA | Player, video out |
| White RCA | Player, audio out, left |
| Red RCA | Player, audio out, right |
| SCART | TV, a SCART input that accepts RGB |
| USB | 5 V USB power supply. Connect it last |

Choose the SCART input on the TV before you connect USB power. Picture and
sound pass through Line21 untouched.

## 2. First start

The TV says "Press Menu on your remote" and "Or Line21's button to use a phone".
Choose one way.

**With a phone**

1. Press Line21's button briefly with a paper clip. The TV shows a network called
   `Line21-XXXX` and its password.
2. Join it on the phone. **Type the password in capital letters**, as on the TV. It
   has only capitals and digits, and never I, O, 0 or 1.
3. Choose your home network on the page that the phone offers to open.
4. Write down the address and PIN on the page.

You can add a remote later, on the dashboard (Line21's web page): Settings ›
**Remote setup**.

**With a remote**

1. Point the remote at the front of Line21 and press each button the TV asks for.
   Back, Play/Pause and Info are optional: press OK to skip one. Use no other
   remote meanwhile, because Line21 reacts to them all.
2. Press Menu, move to **Wi-Fi: none** and press OK. Choose your network and type
   its password with the arrows.

**Open the dashboard**

When Line21 is on your network, the TV shows the dashboard's address and PIN for 15
seconds. They are also in the TV menu, on the row after Wi-Fi. Open the address in a
browser and enter the PIN.

Under Settings › Network and PIN, **Print a label** makes a label with the
password of Line21's own network. Keep it under Line21: you need it to set up
Wi-Fi without a TV. Type it in capital letters.

### Newly built board: adjust RV1

Do this once. RV1, the small trimmer on the board, sets how Line21 reads the disc's
signal, and the best setting varies slightly from board to board.

1. Play a disc with closed captions.
2. On the dashboard, open Settings › Advanced and tap **Adjust RV1** under Signal
   reception.
3. Turn RV1 a little at a time with a small screwdriver, until the marker is in the
   middle of the green band, at about 50 %.

## 3. Watch a film

<p align="center"><img src="images/quick-start/dashboard-now.png" alt="The Now tab: sync status and clock, what is on the TV, the subtitle choice, the Show on TV switch and the remote." width="260"></p>

### Choose subtitles

Subtitles are off when Line21 starts. Press ▲ or ▼ to step through the choices,
or tap **Change** on the dashboard's Now tab.

<p align="center"><img src="images/quick-start/dashboard-subtitles.png" alt="The Subtitles sheet: Off, Closed captions (CC), and your subtitle files." width="260"></p>

- **Closed captions (CC)** come from the disc. If it has none, the TV says "No
  captions found".
- **Your subtitles** are SRT files. Add them under Files › **Upload**.

Subtitles start and pause with the disc picture. If you turn that off (Settings ›
Playback › **Auto start and pause**), press Play/Pause. OK hides or shows the
subtitles.

### Magic Sync

Magic Sync puts your SRT file in time with the disc and keeps it there. Choose the
file and play the disc: there is nothing to set.

Subtitles can show at the wrong time until the sync has locked. Just keep playing.
With steady dialogue it takes about two minutes, and longer if the film opens with a
long scene without dialogue. The next time you play the film, it takes only a few
lines.

**Status on the TV.** Press Info to see status, clock and a dot in the corner. At
other times the dot shows only for a few seconds, when it changes.

| Status | Dot | What it means | Captions needed |
|---|---|---|---|
| Checking sync | Yellow | Line21 compares the disc's captions with the SRT file every 10 seconds | 4 to start |
| Syncing | Yellow | The same, but the clock is clearly wrong. Not always shown | At least 15 that do not fit the clock |
| Confirming sync | Yellow | **The sync has locked.** The clock has moved to the place that fits best, and Line21 tests it with new captions | Usually 15–50 from the start |
| In sync | Green | The place is confirmed, and the subtitles follow the disc | Usually 15–30 more after the lock |
| Not synced | Red | No match after 10 minutes of Syncing. See [Troubleshooting](#magic-sync-and-srt-files) | |
| CC weak | Red | The disc's captions are too weak to use. [Adjust RV1](#newly-built-board-adjust-rv1) | |
| Magic Sync paused | None | You adjusted the timing yourself | |

**When you pause, skip or turn the disc,** just play on. Line21 shows Checking sync
until the place is confirmed again. After a skip or on a new side, it first has to
find the new place.

#### If you adjust the timing

Adjusting pauses Magic Sync, so that your change stays. The next time you pause the disc
or skip, Magic Sync starts again and sets the timing itself. To start it right away:

- *With the remote:* press Menu, move to **Magic Sync** and press OK.
- *On the dashboard:* tap **Adjust** and turn the **Magic Sync** switch off and on.

#### The clock

The clock on the dashboard and under Info is Line21's own, not the player's. It
shows film time in the SRT file: a line that starts at 0:41:10 in the file appears
when the clock reaches 0:41:10.

The clock starts with the disc picture. **Until the sync locks, it can be wrong.**
Side 2, for example, can start at 0:00:00 although the film is an hour in. Magic
Sync then moves the clock to the right film time. From then on it follows the SRT
file, so it can differ from the player's display.

#### How Magic Sync works

Line21 reads when captions appear on the disc and looks for the same pattern in the
SRT file. Only the timing counts, so the file can be in any language. Captions that
describe music and sounds, such as [door slams], are left out.

**The lock** comes when one place fits clearly better than all others, normally twice
in a row. There is no fixed number of captions, because some say more than others. A
match after a silence says a lot. In fast dialogue, something nearly always matches
by chance.

**In sync,** Line21 keeps comparing the 20 latest captions with the file. If the
subtitles drift by 0.4 seconds or more, it corrects the clock.

**The next time,** Line21 recognizes the captions themselves, from a fingerprint that
it saves with the SRT file. Then 3 captions are enough to lock, and 3 more to confirm.

### Synced films and .l21 files

In Files, a new film shows **Not played yet**, then **Learning** until every side
has been synced and played to its end, and then **Synced**. Now you can tap the file
and choose **Download .l21 file**: the subtitles and the complete sync in one file.

**Share it.** Upload the `.l21` file to any other Line21, and the film syncs just
as fast there, from the first play. It must be the same release of the LaserDisc.

**If something went wrong.** Tap the film in Files:

| Problem | Do this |
|---|---|
| A side has the wrong number | ⋯ next to the side › **Edit side**. Other sides follow, and the timing is not changed |
| One side was learned wrong | ⋯ next to the side › **Forget** (not while that side plays), then play the side from its start |
| Everything is wrong | **Reset Magic Sync**. The SRT file stays, and the film is learned again from the start |

**For use outside Line21,** ⋯ next to a synced side › **Download synced (.srt)**
gives you that side as an SRT file timed to your disc.

### Discs without closed captions

Here you set the time yourself. On the Now tab, tap **Adjust** under the
clock, step to the right time and tap **Set** (in the TV menu: **Set clock**).
Fine-tune with ◀ ▶. **Reset to 0:00:00** starts over.

<p align="center"><img src="images/quick-start/dashboard-timing.png" alt="The Timing sheet with the clock, steps of 1 and 10 minutes, Set, the Magic Sync switch and Reset to 0:00:00." width="260"></p>

## 4. Remote and dashboard

The dashboard's Now tab has the same buttons as the remote.

| Button | While you watch |
|---|---|
| ▲ ▼ | Change subtitles |
| ◀ ▶ | Adjust timing: ▶ shows the text earlier, ◀ later. Steps of 0.5 s, larger while you hold the button. Pauses Magic Sync |
| OK | Hide or show subtitles |
| Play/Pause | Start or pause subtitles |
| Info | Clock and sync status. Back closes it |
| Menu | TV menu: ◀ ▶ choose a row, ▲ ▼ change it, OK to act, Back or Menu to close |

The dashboard has three tabs:

- **Now:** what is on the TV, clock, subtitles, the **Show on TV** switch and the
  remote.
- **Files:** upload, download, rename or delete, and see what Magic Sync has
  learned. Tap a file for everything you can do with it. **Record closed
  captions** makes an SRT file from the disc's own captions, one side at a time.
- **Settings:** subtitle style, playback, remote setup, network and PIN, and
  Advanced.

<p align="center"><img src="images/quick-start/dashboard-files.png" alt="The Files tab: Upload, the subtitle files with their Magic Sync status." width="260"></p>

## 5. Troubleshooting

Two tools show where the fault is: **Self test** in the TV menu, and **Signal
reception** under Settings › Advanced on the dashboard. The part names are in the
[connection list](../hardware/rev-b/netlist.md).

### Picture and text on the TV

**No picture or sound from the player.** They pass straight through Line21, even
without USB power. Check the cables first. On a newly built board, check the solder
joints at J1–J3 and at the SCART socket.

**No text at all, not even the menu.** Look at *Picture sync* under Signal reception
while a disc plays.

- *Stable:* Line21 gets the video, so the fault is towards the TV. The SCART input
  must accept RGB, and the cable must have pins 7, 11, 15 and 16 connected; many
  cheap cables lack them. Then check Q1, R21 and R22.
- *No disc picture:* if the player's picture is missing on the TV too, check the
  yellow cable and J1. If the TV shows it, check the sync part: C3, R28, C12, U1
  and Q2 ([voltages](../hardware/rev-b/netlist.md#checks-at-the-first-power-up)).

**Text on a black background, without the film.** The TV input is probably locked to
RGB. Set it to composite or automatic.

**Wrong text color, such as yellow instead of white.** Self test shows a band each of
red, green, blue and white. If a color is missing, check its SCART pin: red 15,
green 11, blue 7. If the steps in a band are uneven, check that color's three
resistors: red R12–R14, green R15–R17, blue R18–R20.

**The text jumps or flickers.** If *Picture sync* says *Unstable*, connect the player
straight to Line21, with no recorder or amplifier in between. On a newly built board,
check R28, C7, C12, R1 and C2 around U1.

### Closed captions

**The film plays, but Line21 says "Waiting for disc" or "Disc not playing".** RV1 is
probably too far off. [Adjust it](#newly-built-board-adjust-rv1). If it says
*Nothing to measure* while the disc plays, first set RV1 to 1.35 V at TP3 (measured
to TP1).

**None found, though the disc has them.** Try a disc that you know has captions, with
the player connected straight to Line21: a device in between can remove them from the
signal. Then [adjust RV1](#newly-built-board-adjust-rv1).

**Garbled captions.** Signal reception shows good and failed reads per second. With
RV1's marker in the green band, failed reads should be close to zero.

### Magic Sync and SRT files

**Never in sync.** Check that the captions are found. If they are, the SRT file is
probably made for another cut of the film. Try another file, then move to **Magic
Sync** in the TV menu and press OK. A file timed for PAL speed is no problem: Line21
tries that by itself.

**Loses sync in the middle of the film.** The disc and the SRT file have different
scenes there. Line21 finds its place again, but only a file made for the same cut fixes
it.

**Wrong letters or question marks.** Save the file as UTF-8. The fonts have Western
European characters only, so Russian and Greek, for example, cannot be shown.

### Network and remote

**Line21 does not join your Wi-Fi.** It needs a 2.4 GHz network with WPA2. A network
with only 5 GHz or only WPA3 does not work.

**The dashboard does not open.**

- The router may have given Line21 a new address. The TV menu shows the right one, on
  the row after Wi-Fi. Reserve the address in the router to keep it.
- With many routers `http://line21` works too. Type `http://`, not `https://`.
- The phone must be on the same network. Guest networks often keep devices apart.
- Some phones block local addresses until you allow the browser to reach devices on
  the local network or nearby. Look at the browser app's permissions in the phone's
  settings.

**The remote does nothing.** Start Self test with the buttons on the dashboard's Now
tab. Its remote step shows every button that Line21 receives: by name if it is
learned, otherwise as a code. If nothing shows, check the IR receiver's pins at J5:
OUT, GND, VS. Ready-made modules often have another order. If only codes show, teach
the remote again: Settings › **Remote setup** on the dashboard.

**The player reacts to the remote too.** Teach Line21 buttons that the player does not
use, or use a remote of another brand.

## 6. Updates and help

**Update the firmware.** Download the latest `line21-<version>.uf2` from
[Releases](https://github.com/cyanopsis/line21/releases) and choose it under
Settings › Advanced › Firmware › **Update from file…**. Keep the power on: Line21
restarts in about a minute. Your settings and files are kept. If the new firmware
does not start, Line21 goes back to the old one.

<p align="center"><img src="images/quick-start/dashboard-firmware.png" alt="Settings › Advanced › Firmware with the version and Update from file…" width="260"></p>

**Start over.** Hold Line21's button for 7 seconds with a paper clip, and release
it when the light goes out. This erases all settings and files, Wi-Fi and the
remote.

**Questions** go to [Discussions](https://github.com/cyanopsis/line21/discussions),
**bugs** to [Issues](https://github.com/cyanopsis/line21/issues). A log helps:
Settings › Advanced › Log › **Start log**, reproduce the problem, and attach the
log from Files. To troubleshoot on your own, see the [log guide](log-guide.md).

---

Written for firmware 1.0.5.
