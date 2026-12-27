# Line21 Rev B – bill of materials

Everything you need to order for one Line21 Rev B, grouped by part type.
The connection list [hardware/rev-b/netlist.md](../hardware/rev-b/netlist.md)
is the reference: if this list and the connection list ever disagree, the
connection list is right.

Check every pinout against the part's datasheet before you build.

**Substitutes.** Most parts are common, but some values were chosen for this
circuit and cannot be swapped without checking the parts around them. The
Notes column says which. When in doubt, use exactly what is listed.

## Board

| Qty | Part | Notes | Refs |
|---|---|---|---|
| 1 | Raspberry Pi Pico 2 WH | **Must be a Pico 2 W** (RP2350 with Wi-Fi): the firmware does not run on a Pico, Pico W or Pico 2 without W. "H" = headers already soldered | U4 |
| 2 | Female header, 1 × 20, 2.54 mm | the Pico sits in these | U4 |
| 1 | LM1881 | DIP-8, sync separator. **No substitute** | U1 |
| 1 | LM311 | DIP-8, comparator. **No substitute** | U2 |
| 2 | IC socket, DIP-8, turned pins | | U1, U2 |
| 3 | 2N3904 | NPN, TO-92. Another small NPN may work, but **TO-92 pin orders differ** (a BC547 is reversed): check before you solder | Q1, Q2, Q3 |
| 1 | 1N4148 | diode, DO-35 | D1 |
| 1 | Trimmer 10 kΩ (103), 1 turn, top adjust | three pins in a triangle (e.g. Bourns 3362P type); another shape needs other holes | RV1 |
| 1 | Push button 12 × 12 mm | 4 pins | SW1 |
| 2 | Test pin | Only something to hold the multimeter probe against: TP1 is GND, TP3 is the caption threshold that you set with RV1. Any single pin works, or a short piece of stiff wire or a cut-off component lead | TP1, TP3 |
| 1 | SCART socket, female, right angle, with a screw hole on each side | 21 pins, PCB mount. Models differ in size and fixing holes, which affects the board and the enclosure | X1 |
| 1 | Prototype board, 80 × 120 mm, 30 × 43 separate plated-through holes, 2.54 mm | **Must have a copper rail along each long edge.** The rails are the ground of the layout: without them you have to make the ground traces yourself, and the layout no longer matches the [assembly guide](assembly-guide.md) | |
| | Bare tinned copper wire, solid, 24–22 AWG (0.2–0.33 mm²) | for the traces on the solder side, 1 m is enough. Thinner is easier to bend, thicker lies straighter | |
| | Insulated hook-up wire, 28–24 AWG (0.08–0.2 mm²) | for the 21 wires on the component side, 2 m is enough. Solid wire is easiest to put through the holes. Choose insulation that does not melt back when you solder, such as PTFE | |

## Resistors (1/4 W, 1%)

| Qty | Value | Refs | Notes |
|---|---|---|---|
| 1 | 68 Ω | R22 | sets the fast blanking level at SCART pin 16: keep the value |
| 1 | 100 Ω | R24 | |
| 4 | 470 Ω | R14, R17, R20, R27 | R14/R17/R20 are part of the color outputs; R27 is sized for the yellow LED (see below) |
| 1 | 680 Ω | R28 | sync filter, together with C7 |
| 4 | 1 kΩ | R13, R16, R19, R21 | R13/R16/R19 are part of the color outputs |
| 5 | 2.2 kΩ | R11, R12, R15, R18, R23 | R12/R15/R18 are part of the color outputs |
| 1 | 6.8 kΩ | R10 | reference voltage divider, with R9 |
| 3 | 10 kΩ | R2, R3, R9 | R2/R3 keep 5 V away from the Pico: keep the values |
| 1 | 82 kΩ | R5 | field signal level shifter, with R4 |
| 1 | 100 kΩ | R4 | field signal level shifter, with R5 |
| 1 | 470 kΩ | R8 | |
| 1 | 680 kΩ | R1 | sets the LM1881's timing, with C2: keep the value |

The color outputs are three small resistor DACs (2.2 kΩ, 1 kΩ and 470 Ω per
color) into the TV's 75 Ω input. Their values set the colors and the signal
level, so use exactly these values.

24 resistors in all.

## Capacitors

| Qty | Value | Type | Refs |
|---|---|---|---|
| 1 | 470 pF | ceramic, 50 V, NP0/C0G recommended, 5.08 mm lead spacing. Sync filter: keep the value | C7 |
| 7 | 100 nF | ceramic, 50 V, 5.08 mm lead spacing | C1, C2, C3, C5, C9, C11, C12 |
| 3 | 10 µF | electrolytic, 50 V, radial, 2.5 mm lead spacing | C4, C6, C8 |

## Connectors and cables to the panels

The LED, the IR receiver and the three RCA jacks sit in the enclosure walls and
reach the board on short cables. With JST XH connectors on the board, the board
can be lifted out of the enclosure without a soldering iron. You can solder the
cables straight to the board instead and skip the connectors, but then the board
and the enclosure walls are tied together, which makes assembly and repairs much
harder.

| Qty | Part | Refs | Notes |
|---|---|---|---|
| 4 | JST XH 2-pin header, with housing and crimp contacts | J1, J2, J3, J4 | optional, see above |
| 1 | JST XH 3-pin header, with housing and crimp contacts | J5 | optional, see above |
| 3 | RCA jack for panel mounting (yellow, white, red) | to J1–J3 | video, audio left, audio right |
| 1 | LED, yellow, 5 mm | D2, to J4 | The color and R27 (470 Ω) belong together: another color may need another resistor |
| 1 | IR receiver TSOP38238 (38 kHz) | U3, to J5 | Other 38 kHz receivers may have another pin order: check it, the cable is wired for this one |
| | Stranded wire, 28–22 AWG (0.08–0.33 mm²), for the cables | | |
| | Heat-shrink tubing, for the soldered legs | | |

## To connect it

| Qty | Part |
|---|---|
| 1 | SCART cable, fully wired (21 pins, with RGB), to the TV |
| 1 | RCA cable (video + stereo audio) from the LaserDisc player |
| 1 | Micro-USB cable and a 5 V USB power supply for the Pico |
| 1 | Optional: IR remote (38 kHz) to be learned by Line21: NEC, Samsung, Panasonic, Sony, RC5 and RC6 style codes are recognized, e.g. the LaserDisc player's own remote |

## Enclosure (optional)

The 3D-printed enclosure is described in the [Enclosure Guide](enclosure-guide.md),
and its files are in [enclosure/](../enclosure/). It fits only if your board has the
same size and mounting holes and your SCART socket has the same shape and screw holes;
parts from other suppliers can differ.

| Qty | Part |
|---|---|
| 4 | M2 × 6 screws (board to bottom plate, straight into the plastic) |
| 4 | M3 heat-set brass inserts, 4.6 mm wide, up to 5.7 mm long |
| 4 | M3 × 8 screws with a head up to 2 mm high (bottom plate) |
| 2 | Self-tapping screws 3 × 10, pan head (SCART socket) |
