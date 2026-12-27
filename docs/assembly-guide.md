<picture>
  <source media="(prefers-color-scheme: dark)" srcset="images/line21_logo_dark.svg">
  <img src="images/line21_logo_light.svg" alt="Line21" width="240">
</picture>

# Assembly Guide

This guide shows how to build the Line21 board by hand on a prototype board. It
assumes that you can solder, know the components and can use a multimeter.

The layout puts easy soldering before a small or clever board. The traces are short,
straight pieces of bare wire, as a rule with a free row of holes between different
signals. Longer connections are insulated wires on the other side of the board. Only
the area around the SCART socket is tight.

The soldering is split into eight stages. The checks come after it, in stages 9 and
10, followed by the jacks, the LED, the IR receiver and the first start.

## Before you start

**Parts.** Everything to order, including the wire, is in the [bill of
materials](bom.md). The [connection list](../hardware/rev-b/netlist.md) is the
reference for every pin.

**Board.** You need a prototype board of 80 × 120 mm with 30 × 43 separate,
plated-through holes, 2.54 mm apart, and a copper rail along each long edge.

**The two rails matter.** Both are GND, and many traces and solder bridges end in
them. On a board without rails you have to make the ground traces yourself, and the
layout no longer matches this guide.

**The side with the rails is the solder side.** Turn it down before you fit the
first parts in stage 1. Otherwise they end up on the wrong side of the board.

Holes are named by row and column, as in the pictures: M13 is row M, column 13. Rows
run A–Z (there is no W) and then a–r, so A and a are different rows. The SCART
socket sits at column 01. The markings on your board may differ: then go by the
pictures.

Row l (lowercase L) and row I (capital i) look alike. Holes in row l are therefore
written like this: `l09`.

<p align="center"><img src="images/assembly/overview.png" alt="The finished board without its insulated wires, component side" width="760"></p>

**Check first**, against the datasheets of your own parts:

- the pin numbers of the SCART socket
- the pin order of the 2N3904: emitter, base, collector
- the push button: n04 and `l09`, two diagonal pins, must connect only while it is
  pressed
- the trimmer: the two outer pins read 10 kΩ in every position

Measure each resistor before you solder it.

### Reading the pictures

Pictures of the solder side are mirrored, with column 30 on the left, as you see the
board when you turn it over.

- **Black** is GND, **red** is supply (5 V or 3.3 V), **purple** is signal. Thick
  lines are the traces of this stage, thin lines are already there.
- **White circle:** solder the trace to the board here.
- **White bar:** a solder bridge between two neighboring holes. A trace stops one
  hole before a pin, and the bridge joins them.
- **Yellow dot:** a pin. New ones are larger. A pin that comes out in a trace is
  soldered straight to it.
- **Yellow square:** pin 1 of the Pico and the ICs.
- **Orange number:** the number of the trace in the table.
- **Red edge** on a transistor: its flat side.

## Stage 1: headers, IC sockets and SCART socket

<p align="center"><img src="images/assembly/stage-1-component-side.png" alt="Stage 1, component side" width="760"></p>

| Part | Holes | Note |
|---|---|---|
| Pico, pins 1–20 | A21–T21 | female header, pin 1 in A21 |
| Pico, pins 21–40 | T28–A28 | female header, pin 40 in A28 |
| U1 socket (LM1881) | pin 1 in X17 | **notch to the right** |
| U2 socket (LM311) | pin 1 in o14 | notch to the left |
| SCART socket | pin 1 in X03, pin 21 in H03 | even pins in column 01, odd pins in column 03; solder all of them |

Leave the Pico out until stage 10, and the ICs until stage 12.

**The SCART socket can be hard to fit.** Its pins are straight and evenly spaced, so
bend them slightly together in pairs, as the picture shows, until they go into the
holes. It may not go all the way down to the board. The center of the screw hole on
each side should be about 9 mm above the top of the board.

<p align="center"><img src="images/assembly/photo-scart-pins.jpg" alt="Photo of the pins of the SCART socket in the board" width="600"></p>

## Stage 2: traces

Bare wire on the solder side, 24 traces. Where two black traces meet, solder them
together.

<p align="center"><img src="images/assembly/stage-2-solder-side.png" alt="Stage 2, solder side" width="760"></p>

| Trace | Net | Path |
|---|---|---|
| 1 | 5 V | A27, A23, b23 |
| 2 | 5 V for U1 | a18, a19, b19 |
| 3 | 3.3 V | E27, E26, j26 |
| 4 | 3.3 V | c26, c27 |
| 5 | 3.3 V | f26, f27 |
| 6 | IR receiver supply | p25, p29 |
| 7 | GND | left rail, along row r, right rail |
| 8 | GND | left rail, d24 |
| 9 | GND | O13, d13 |
| 10 | GND | Z21, d21 |
| 11 | GND | n13, r13 |
| 12 | GND | m18, r18 |
| 13 | GND | left rail, n03 |
| 14 | GND | q23, r23 |
| 15 | GND | C29, right rail |
| 16 | GND | M29, right rail |
| 17 | GND | R29, right rail |
| 18 | Red | A13, D13 |
| 19 | Green | E15, G15 |
| 20 | Blue | I13, K13 |
| 21 | Reference voltage | b03, b10 |
| 22 | Clamped video | f02, f09 |
| 23 | Captions (CC) | h15, k15 |
| 24 | CC threshold | h29, j29, j28 |

The left rail is the one at column 01, on the right in the picture.

Then make the 10 solder bridges. Count the rows twice at E28: it is the fifth pin
from the top. D28, next to it, stays unconnected.

## Stage 3: traces at the SCART socket

This is the tight part: different signals run in neighboring holes. Finish one trace
with its bridges before you start the next.

<p align="center"><img src="images/assembly/stage-3-solder-side.png" alt="Stage 3, solder side" width="760"></p>

| Trace | Net | Path |
|---|---|---|
| 25 | GND | left rail, G07 |
| 26 | Video | I02, I06 |
| 27 | GND | left rail, K02 |
| 28 | Fast blanking | L02, L06 |
| 29 | GND | left rail, N02 |
| 30 | GND | left rail, Q02 |
| 31 | Audio left | S02, R02, R07 |
| 32 | GND | left rail, T02 |
| 33 | Audio ground | U02, U08, T08 |
| 34 | Audio right | V02, Y02, Y08 |

Then make the 11 solder bridges. Audio ground is purple because it is not GND: the
two must never touch. The SCART pins in I01, O01, P01, R01, S01 and V01 stay
unconnected.

## Stage 4: resistors and diode

<p align="center"><img src="images/assembly/stage-4-component-side.png" alt="Stage 4, component side" width="760"></p>

| Value | Parts and holes |
|---|---|
| 68 Ω | R22 M06–M10 |
| 100 Ω | R24 k26–o26 |
| 470 Ω | R14 D14–D20, R17 G14–G20, R20 K14–K20, R27 m21–m25 |
| 680 Ω | R28 P17–T17 |
| 1 kΩ | R13 B14–B20, R16 F14–F20, R19 J14–J20, R21 L12–L20 |
| 2.2 kΩ | R11 i11–i15, R12 A14–A20, R15 E14–E20, R18 I14–I20, R23 N16–N20 |
| 6.8 kΩ | R10 b06–d06 |
| 10 kΩ | R2 Y19–Z19, R3 Y20–Z20, R9 Z11–b11 |
| 82 kΩ | R5 O11–O12 |
| 100 kΩ | R4 Q11–U11 |
| 470 kΩ | R8 d05–f05 |
| 680 kΩ | R1 b15–d15 |
| 1N4148 | D1: **cathode (band) in f08**, anode in b08 |

R1, R2, R3, R5, R8, R9 and R10 stand upright.

<p align="center"><img src="images/assembly/stage-4-solder-side.png" alt="Stage 4, solder side" width="760"></p>

Then make the 27 solder bridges.

## Stage 5: the other components

<p align="center"><img src="images/assembly/stage-5-component-side.png" alt="Stage 5, component side" width="760"></p>

| Part | Holes | Note |
|---|---|---|
| 100 nF | C1 b18–d18, C2 b14–d14, C3 f03–h03, C5 p28–r28, C9 c28–c30, C11 `l13`–m13, C12 T16–V16 | C11 sits in two neighboring holes: bend its leads |
| 470 pF | C7 T13–T15 |  |
| 10 µF | C4 + b04, − d04 · C6 + p26, − r26 · C8 + a24, − c24 | polarized |
| Q1 | E M11, B M12, C M13 | flat side toward row r; a few mm above the board, clear of R21's lead in L12 |
| Q2 | E X18, B X19, C X20 | flat side toward row r |
| Q3 | E P12, B P11, C P10 | **flat side toward row A**; a few mm above the board, clear of R4's lead in Q11 |
| RV1 | outer pins f28 and f30, wiper g29 |  |
| SW1 | `l04`, `l09`, n04, n09 |  |
| J1 video | H07, I07 |  |
| J2 audio left | R08, S08 |  |
| J3 audio right | V08, X08 |  |
| J4 LED | m19, m20 |  |
| J5 IR receiver | p22, p23, p24 |  |
| Test pins | TP1 r19 (GND), TP3 i29 (CC threshold) | to hold the multimeter probe against; a piece of stiff wire also works |

<p align="center"><img src="images/assembly/stage-5-solder-side.png" alt="Stage 5, solder side" width="760"></p>

Then make the 33 solder bridges. At SW1, only n04 is bridged to GND. `l04` and n09
stay unconnected.

## Stages 6 to 8: insulated wires

21 insulated wires on the component side, in three stages so that few of them cross
in the same picture. They are drawn straight: lead them around the components and
cut them to fit. Red wires carry supply, the other colors only tell the wires apart.

Each end goes down through its hole and is soldered on the solder side, where it is
marked with the same number and letter. Most ends are then bridged to the hole
beside them. An end that comes out in a trace is soldered straight to it.

## Stage 6: wires 1–7

<p align="center"><img src="images/assembly/stage-6-component-side.png" alt="Stage 6, component side" width="760"></p>

| Wire | Signal | From a to b |
|---|---|---|
| 1 | Green | F13 to P04 |
| 2 | Clamped video | O17 to f07 |
| 3 | Audio left | R06 to V04 |
| 4 | Sync | X21 to M20 |
| 5 | 3.3 V | j11 to b26 |
| 6 | Captions (CC) | j15 to Q20 |
| 7 | CC threshold | p16 to j29 |

<p align="center"><img src="images/assembly/stage-6-solder-side.png" alt="Stage 6, solder side" width="760"></p>

9 solder bridges.

## Stage 7: wires 8–14

<p align="center"><img src="images/assembly/stage-7-component-side.png" alt="Stage 7, component side" width="760"></p>

| Wire | Signal | From a to b |
|---|---|---|
| 8 | Blue | J12 to S04 |
| 9 | 3.3 V | N15 to V26 |
| 10 | LED | T29 to `l25` |
| 11 | 3.3 V | Y11 to X26 |
| 12 | 5 V | a19 to Y23 |
| 13 | Button | `l10` to U21 |
| 14 | 5 V | `l12` to Z23 |

<p align="center"><img src="images/assembly/stage-7-solder-side.png" alt="Stage 7, solder side" width="760"></p>

10 solder bridges.

## Stage 8: wires 15–21

<p align="center"><img src="images/assembly/stage-8-component-side.png" alt="Stage 8, component side" width="760"></p>

| Wire | Signal | From a to b |
|---|---|---|
| 15 | Red | C13 to M04 |
| 16 | Video | I04 to i03 |
| 17 | 5 V | M14 to V23 |
| 18 | Field signal | P09 to O20 |
| 19 | LM1881 field output | V11 to b16 |
| 20 | Clamped video | p15 to f04 |
| 21 | IR signal | p21 to S20 |

<p align="center"><img src="images/assembly/stage-8-solder-side.png" alt="Stage 8, solder side" width="760"></p>

10 solder bridges.

### The soldered board

A finished board, for reference. The Pico and the ICs are already in place here, but
leave yours out until stages 10 and 12. Your wires can have other colors.

<p align="center"><img src="images/assembly/photo-component-side.jpg" alt="Photo of the soldered board, component side" width="600"></p>

<p align="center"><img src="images/assembly/photo-solder-side.jpg" alt="Photo of the soldered board, solder side" width="600"></p>

## Stage 9: checks without power

The Pico and the ICs are out, and no cables are connected. Look at the solder joints
in each outline before you measure.

<p align="center"><img src="images/assembly/stage-9-checks.png" alt="Checks 1 to 9 on the solder side, with the expected values" width="760"></p>

- **Check 1:** if it beeps, do not connect USB until you have found the short. A
  short beep while C8 charges is normal.
- **Check 7:** black probe on a16, red probe on the rail.
- **Look for what the measurements do not show:** the solder bridges a15–b15 and
  b14–b15 at U1, and solder between two neighboring pins, above all along the Pico
  (A21–T21) and at the IC sockets.

## Stage 10: Pico, RV1 and checks with power

1. Put the Pico in its headers, with the USB connector facing the edge of the board.
   Leave the ICs out. Connect USB.
2. **Important:** on the component side, measure between TP3 and TP1, and turn RV1
   until it reads **1.35 V**. This is a starting value: with a disc playing, you
   fine-tune it on the dashboard ([Quick Start](quick-start.md#newly-built-board-adjust-rv1)).
3. For the checks in the picture, the black probe can stay on the GND rail. Take
   care with the red probe: a slip to the next pin can damage the Pico.

<p align="center"><img src="images/assembly/stage-10-checks.png" alt="Checks 10 to 17 on the solder side, with the expected voltages" width="760"></p>

### If a check fails

If the joints in the outline are good, look here. Start with the lowest number,
because later checks can depend on earlier ones.

| Check | Wire | Solder bridge |
|---|---|---|
| 2 |  | between that pin and its ground trace |
| 3 | 4 |  |
| 4 | 6 |  |
| 5 | 18 |  |
| 6 | 2, 20 | O17–P17 |
| 7 | 19 | U11–V11, Q11–P11, O11–P11, O12–O13 |
| 8 | 12 |  |
| 9 | 5 | i11–j11 |
| 10 | 12 | A27–A28 |
| 11 | 14 |  |
| 12 | 17 |  |
| 13 | 9 | E27–E28, N15–N16 |
| 14 |  | j26–k26 |
| 15 |  | Z19–a19, Z20–Z21 |
| 16 | 11 | Y11–Z11 |
| 17 | 7 | g29–h29 |

## Stage 11: RCA jacks, LED and IR receiver

Each part has a cable with a JST plug that goes to J1–J5. Follow the holes in the
picture, because the plug itself does not show which side is which.

<p align="center"><img src="images/assembly/stage-11-panel-parts.png" alt="RCA jacks, LED and IR receiver, with the hole that each wire goes to" width="760"></p>

| RCA jack | Center | Shield |
|---|---|---|
| J1 video (yellow) | I07 | H07 |
| J2 audio left (white) | R08 | S08 |
| J3 audio right (red) | X08 | V08 |

- The shield of the video jack is GND, the shields of the audio jacks are audio
  ground. Do not mount the video jack and the audio jacks in the same metal plate,
  which would join them.
- The two audio cables are not alike: on J2 the center is in the upper hole, on J3
  in the lower one.
- Other IR receivers and ready-made IR modules can have another pin order. Check
  yours before you connect it.
- Cover the soldered legs of the LED, the IR receiver and the RCA jacks with
  heat-shrink tubing.

## Stage 12: ICs and first start

1. Unplug USB. Put in the ICs. They point in opposite directions: U1 (LM1881) has
   pin 1 in X17 and its **notch to the right**, U2 (LM311) has pin 1 in o14 and its
   notch to the left.
2. Plug the cables into J1–J5.
3. Install the partition table, then the firmware: [Build your
   own](../README.md#build-your-own), step 3.
4. Follow the [Quick Start](quick-start.md). It also has a troubleshooting section.
