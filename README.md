<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/line21_logo_tagline_dark.svg">
    <img src="docs/images/line21_logo_tagline_light.svg" alt="Line21 – subtitles for LaserDisc" width="420">
  </picture>
</p>

# Line21

Line21 is a small box that adds subtitles to LaserDisc. It sits between the
player and a TV with a SCART input that accepts RGB. The subtitles come from the
disc's own closed captions (line 21), or from an SRT file that you upload over
Wi-Fi. On discs with closed captions, SRT files are synced to the film
automatically.

**Picture and sound pass through untouched.** They go by wire straight from the
player to the TV, never digitized or re-encoded. Line21 only reads the video
signal, and the TV shows the subtitles on top as a separate RGB signal (SCART
fast blanking).

<p align="center"><img src="docs/images/line21_tv_and_dashboard.jpg" alt="A LaserDisc film on a TV with subtitles from Line21, next to the dashboard showing the same subtitle." width="880"></p>

## Features

- Closed captions read from the disc
- *Magic Sync*: keeps SRT files in sync with the disc
- Dashboard in the browser of your phone or computer: Wi-Fi setup, files,
  settings and remote control
- On-screen menu for an IR remote

## Requirements and limitations

**You need**

- A LaserDisc player with composite video and stereo audio out (RCA), for NTSC
  only or for both PAL and NTSC.
- A TV with a SCART input that accepts RGB, and that can already show the
  player's picture (NTSC discs need a TV that accepts NTSC).
- A phone or computer, and a 2.4 GHz Wi-Fi network.
- A disc with closed captions.
- Optional: an IR remote, for example the player's own.
- To build it: soldering experience and a multimeter. Recommended: a microscope
  for the soldering and a 3D printer for the enclosure.

**Limitations**

- Magic Sync needs a disc with closed captions. Without them you set the time
  yourself, and the subtitles start and pause with the disc picture.
- Video in is composite only (RCA), no S-video. Video out is SCART only. There is no
  composite output (RCA) for TVs without SCART, but one might be added in a later version.
- The fonts have Western European characters. Other alphabets, such as Greek or
  Cyrillic, need your own build of the firmware with those characters added in
  `tools/font.py`.

**Not tested with**

- Other players than the one below (NTSC only). Any player with composite video
  out should work, also those that play both PAL and NTSC.
- Players that turn the disc by themselves (auto reverse). The subtitles should
  sync, but it is unclear how Magic Sync numbers the sides there.
- PAL discs. SRT files may work, but closed captions, Magic Sync and the
  automatic start and pause are built around the NTSC signal.
- Players with SCART instead of RCA outputs. A SCART to RCA adapter should work
  if the player sends composite video on its SCART output.

### Tested with

| Player | TV | Result | Reported by |
|---|---|---|---|
| Yamaha CDV-870 | Philips 28PT4418 (CRT) | Works | the author |

## Status

| Part | Status |
|---|---|
| Firmware | Version 1.0.0: [Releases](https://github.com/cyanopsis/line21/releases) |
| Assembly guide | [docs/assembly-guide.md](docs/assembly-guide.md) |
| Enclosure | Work in progress |
| Quick start guide | [docs/quick-start.md](docs/quick-start.md) |

## Build your own

1. Order the parts: [bill of materials](docs/bom.md).
2. Build the board on a prototype board, by hand: [assembly guide](docs/assembly-guide.md).
   To make a layout of your own, start from the
   [connection list](hardware/rev-b/netlist.md) with every part and connection.
3. Download `line21-partitions.uf2` and the latest `line21-<version>.uf2` from
   [Releases](https://github.com/cyanopsis/line21/releases). Hold the Pico's
   BOOTSEL button while you plug it in, and a drive appears. Copy
   `line21-partitions.uf2` to it first. When the drive is back, copy
   `line21-<version>.uf2`. Later updates are installed from the dashboard.
4. Follow the [quick start guide](docs/quick-start.md).

## Contributing

Questions and ideas go to [Discussions](https://github.com/cyanopsis/line21/discussions),
bugs to [Issues](https://github.com/cyanopsis/line21/issues). Pull requests for
the firmware are welcome: describe the change and how you tested it on real
hardware. How to build and test the firmware, and the rules for changes, are in
[CONTRIBUTING.md](CONTRIBUTING.md).

## Ideas for the future

Ideas, not promises:

- Room for more and longer films: a board with more flash (e.g. Pimoroni Pico
  Plus 2 W) or a microSD card.
- A CC threshold set by the firmware instead of a trimmer.
- Faster syncing with the Philips codes (chapter, frame) on the disc. This is only
  a theory so far: we don't know if any player passes the codes on in a form that
  Line21 can use. It has to be tested with more players.
- Composite out, for TVs without a SCART input that accepts RGB. The subtitles are
  drawn into the picture in black, white and gray. Needs new hardware. SCART stays
  as it is.
- Factory-made circuit boards and kits for sale, if there is enough interest. This
  has to be looked into first.
- S-video from the player, which can give a better picture than composite. Needs
  new hardware.

## License

- Firmware and tools: GNU GPL v3.0 or later
- Hardware design: CC BY-NC-SA 4.0. Build it, but don't sell boards, kits or
  boxes made from these files without permission.
- Documentation: CC BY-SA 4.0
- The name "Line21" and the logo are not covered by these licenses.

Details and third-party files: [LICENSE.md](LICENSE.md).
