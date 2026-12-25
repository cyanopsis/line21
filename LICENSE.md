# Licensing

Copyright © 2026 Cyanopsis

Line21 is made of three kinds of work, under three licenses. The full license
texts are in [LICENSES/](LICENSES/).

| Part | What it covers | License |
|---|---|---|
| Firmware and tools | Source code in the repository root (`*.c`, `*.h`, `*.pio`, `page.html`, `CMakeLists.txt` and other build files), `tools/` and `tests/` | [GNU GPL v3.0 or later](LICENSES/GPL-3.0-or-later.txt) |
| Hardware design | `hardware/` (connection lists, parts lists, errata), `enclosure/` (CAD scripts and generated STEP/STL files), and the assembly guide with the board layout (`docs/assembly-guide.md` and `docs/images/assembly/`) | [CC BY-NC-SA 4.0](LICENSES/CC-BY-NC-SA-4.0.txt) |
| Documentation | The rest of `docs/`, and the `README.md` files | [CC BY-SA 4.0](LICENSES/CC-BY-SA-4.0.txt) |

## In plain words

- **Build one.** Anyone may build a Line21 for themselves, a friend or a club,
  and change the design.
- **Improve the firmware.** The firmware is open source. Pull requests are
  welcome, and you may share and sell modified firmware under the GPL.
- **Don't sell copies of the hardware design.** You may not sell boards, kits or
  finished boxes made from these design files without the author's written
  permission. Want to sell? Ask.

This summary is not a substitute for the license texts. Where they differ, the
license texts apply.

## Name and logo

The name "Line21" and the Line21 logo (including the logo files in
`docs/images/`, `tools/logo/` and `enclosure/`, and the logo in the firmware)
are not covered by any of the licenses above. Don't use them for something you
sell, or in a way that suggests that the author made or endorses it.

## Third-party files

These files keep their own licenses, stated in the files:

| File | Origin | License |
|---|---|---|
| `dhcpserver.c`, `dhcpserver.h` | pico-examples (from the MicroPython project) | MIT |
| `dnsserver.c`, `dnsserver.h` | pico-examples (Raspberry Pi) | BSD-3-Clause |
| `pico_sdk_import.cmake` | Raspberry Pi Pico SDK | BSD-3-Clause |
| `tools/fonts/bedstead.c` | Bedstead font | CC0 1.0 (`tools/fonts/bedstead-COPYING.txt`) |
| `tools/fonts/VT323-Regular.ttf` | VT323 font | SIL Open Font License 1.1 (`tools/fonts/VT323-OFL.txt`) |
| `font.h` (generated) | Glyphs rendered from DejaVu Sans Condensed Bold, Bedstead and VT323 | The fonts' own licenses (DejaVu Fonts License, CC0, SIL OFL 1.1) |

## Software in the built firmware

The firmware file on the Releases page also contains the Raspberry Pi Pico SDK
(BSD-3-Clause), lwIP (BSD-3-Clause), TinyUSB (MIT) and cyw43-driver, the Wi-Fi driver
for the Pico 2 W. Their copyright notices and license texts are in
[LICENSES/firmware-third-party.txt](LICENSES/firmware-third-party.txt).

The license of cyw43-driver allows use only with Raspberry Pi chips, which the GPL
does not allow for on its own. Line21 therefore gives this extra permission:

> Additional permission under GNU GPL version 3 section 7: If you modify this
> Program, or any covered work, by linking or combining it with cyw43-driver (or a
> modified version of that library), containing parts covered by the terms of its
> LICENSE or LICENSE.RP, the licensors of this Program grant you additional
> permission to convey the resulting work.

## Film image

The film frame and subtitle text in `docs/images/line21_tv_and_dashboard.jpg`
belong to their owners and are not covered by any of the licenses above. They
are there only to show what Line21 does.
