# Line21 Rev B – connection list

Every component and every connection of the Line21 board. This list is the
schematic of record. It is frozen: faults found later go into
[errata.md](errata.md). The board layout is not part of it: the
[assembly guide](../../docs/assembly-guide.md) has one for a prototype board.

The circuit has been tested, and a complete board has been built by hand from
this list. A script has checked that every pin of every part is in exactly one
net or in the list of unconnected pins.

Needs firmware 0.13.101 or later. Check every pinout against the part's datasheet
before you build.

## Components

| Ref | Value / part | Package | Function |
|---|---|---|---|
| U4 | Raspberry Pi Pico 2 WH | module in two 20-pin female headers | controller, Wi-Fi |
| U1 | LM1881 | DIP-8 in turned-pin socket | sync separator: composite sync and odd/even field |
| U2 | LM311 | DIP-8 in turned-pin socket | caption (CC) slicer |
| U3 | TSOP38238 | 3-pin, on a cable to J5 | IR receiver, 38 kHz |
| Q1 | 2N3904 | TO-92 (E–B–C) | fast blanking driver |
| Q2 | 2N3904 | TO-92 (E–B–C) | sync level shifter, 5 V to 3.3 V (common base) |
| Q3 | 2N3904 | TO-92 (E–B–C) | field signal level shifter (common emitter, open collector) |
| D1 | 1N4148 | DO-35 | sync tip clamp |
| R1 | 680 kΩ | axial | LM1881 Rset |
| R2 | 10 kΩ | axial | Q2 base divider, top |
| R3 | 10 kΩ | axial | Q2 base divider, bottom |
| R4 | 100 kΩ | axial | Q3 base series |
| R5 | 82 kΩ | axial | Q3 base to GND |
| R8 | 470 kΩ | axial | clamp bleed |
| R9 | 10 kΩ | axial | VREF divider, top |
| R10 | 6.8 kΩ | axial | VREF divider, bottom |
| R11 | 2.2 kΩ | axial | CC pull-up |
| R12, R15, R18 | 2.2 kΩ | axial | color DAC bit 0 (red, green, blue) |
| R13, R16, R19 | 1 kΩ | axial | color DAC bit 1 |
| R14, R17, R20 | 470 Ω | axial | color DAC bit 2 |
| R21 | 1 kΩ | axial | Q1 base |
| R22 | 68 Ω | axial | fast blanking series |
| R23 | 2.2 kΩ | axial | sync pull-up |
| R24 | 100 Ω | axial | IR supply filter |
| R27 | 470 Ω | axial | status light series |
| R28 | 680 Ω | axial | sync low-pass filter, series |
| C1 | 100 nF ceramic | 5.08 mm | U1 (LM1881) supply decoupling, at pins 8 and 4 |
| C2 | 100 nF ceramic | 5.08 mm | LM1881 Rset capacitor |
| C3 | 100 nF ceramic | 5.08 mm | video coupling |
| C4 | 10 µF electrolytic | radial 2.5 mm | VREF decoupling |
| C5 | 100 nF ceramic | 5.08 mm | IR supply filter |
| C6 | 10 µF electrolytic | radial 2.5 mm | IR supply filter |
| C7 | 470 pF ceramic (NP0/C0G recommended) | 5.08 mm | sync low-pass filter, shunt |
| C8 | 10 µF electrolytic | radial 2.5 mm | +5 V decoupling |
| C9 | 100 nF ceramic | 5.08 mm | +3.3 V decoupling at the trimmer |
| C11 | 100 nF ceramic | 5.08 mm | U2 supply decoupling |
| C12 | 100 nF ceramic | 5.08 mm | LM1881 input coupling |
| RV1 | 10 kΩ trimmer (marked 103), 1 turn, screwdriver adjust from the top | 3 pins in a triangle: outer pins 5.08 mm apart, wiper 2.54 mm off their line, in the middle | CC threshold at TP3 (see [Settings](#settings)) |
| SW1 | push button 12 × 12 mm | 4 pins | reset (hold 7 s: factory reset) |
| TP1 | test pin | 1 pin | GND |
| TP3 | test pin | 1 pin | CC threshold |
| J1 | JST XH 2-pin | 2.5 mm | video in (RCA jack in the back wall) |
| J2 | JST XH 2-pin | 2.5 mm | audio left in (RCA jack, white) |
| J3 | JST XH 2-pin | 2.5 mm | audio right in (RCA jack, red) |
| J4 | JST XH 2-pin | 2.5 mm | status light D2 |
| J5 | JST XH 3-pin | 2.5 mm | IR receiver U3 |
| X1 | SCART socket, female, right angle | 21 pins, two rows | to the TV |

Off the board: D2 (status light, yellow 5 mm LED) on a cable to J4 and U3 (IR
receiver) on a cable to J5, both in the front wall, and three panel RCA jacks in
the back wall on cables to J1–J3. Power is 5 V through the Pico's USB connector.

Numbers not used: R6, R7, R25, R26, C10, RV2 and TP2.

## Pin conventions

- **Pico (U4):** physical pin 1–40, GPIO name in brackets.
- **SCART (X1):** pin 1–21 of Line21's socket, function in brackets as seen from
  Line21, which drives the TV.
- **LM1881 (U1)** (TI SNLS384G): 1 CSOUT composite sync out, 2 CVIN composite
  video in, 3 VSOUT vertical sync out, 4 GND, 5 BPOUT burst/back porch out,
  6 RSET, 7 OEOUT odd/even field out, 8 VCC. **Pin 1 is an output.**
- **LM311 (U2):** 1 GND (emitter output), 2 IN+, 3 IN−, 4 V−, 5 BALANCE,
  6 BALANCE/STROBE, 7 OUT (open collector), 8 V+.
- **TSOP38238 (U3)** (Vishay): 1 OUT, 2 GND, 3 VS. Not in the nets below: it
  connects to J5 pin for pin, with a straight cable. A ready-made IR module can
  have another pin order (such as S, +, −) and must then be rewired.
- **2N3904 (Q1, Q2, Q3):** TO-92 pin 1 emitter, 2 base, 3 collector (onsemi;
  check the maker of yours).
- **1N4148 (D1):** K = cathode (band), A = anode.
- **Electrolytics:** + and −. Other two-pin parts: 1 and 2 as listed.
- **Trimmer (RV1):** 1 and 3 are the outer pins, 2 is the wiper (off the line of
  the other two). Check with an ohmmeter before soldering: 1 to 3 reads 10 kΩ
  whatever the setting. Swapping 1 and 3 only reverses the direction of rotation.
- **SW1:** pins 1–4 at the four corners; 2 and 3 are diagonal, so the switch
  works whichever way the internal pairs run. Check with a continuity tester
  that 2–3 connect only when pressed.
- **JST:** J1.1 GND, J1.2 video. J2.1 audio left, J2.2 audio ground.
  J3.1 audio ground, J3.2 audio right. J4.1 GND (LED cathode), J4.2 LED anode
  side. J5.1 IR out (to GP14), J5.2 GND, J5.3 IR supply (IRV).

## Nets

| Net | What it carries | Pins |
|---|---|---|
| GND | Ground | C1.2, C2.2, C4.-, C5.2, C6.-, C7.2, C8.-, C9.2, C11.2, J1.1, J4.1, J5.2, Q3.E, R1.2, R3.2, R5.2, R8.2, R10.2, RV1.3, SW1.2, TP1.1, U1.4 (GND), U2.1 (GND), U2.4 (V-), U4.23 (GND), U4.28 (GND), U4.38 (GND), X1.5 (blue GND), X1.9 (green GND), X1.13 (red GND), X1.14 (data GND), X1.17 (video GND), X1.18 (blanking GND), X1.21 (shield) |
| V5 | +5 V from USB (Pico VBUS) | C1.1, C8.+, C11.1, Q1.C, R2.1, U1.8 (VCC), U2.8 (V+), U4.40 (VBUS) |
| V33 | +3.3 V from the Pico regulator | C9.1, R9.2, R11.2, R23.2, R24.2, RV1.1, U4.36 (3V3(OUT)) |
| VIN | Composite video from the player, passed through to the TV | C3.2, J1.2, X1.19 (video out) |
| VCL | Clamped video (AC-coupled through C3, sync tips clamped by D1) | C3.1, D1.K (cathode), R8.1, R28.2, U2.2 (IN+) |
| VF | Clamped video after the low-pass filter R28/C7 | C7.1, C12.1, R28.1 |
| VREF | Clamp reference, about 1.34 V (R9/R10) | C4.+, D1.A (anode), R9.1, R10.1 |
| TP3 | CC threshold (RV1 wiper) | RV1.2, TP3.1, U2.3 (IN-) |
| SYNC | Sync pulses to the Pico (open collector, pull-up R23) | Q2.C, R23.1, U4.14 (GP10) |
| CC | Caption data to the Pico (open collector, pull-up R11) | R11.1, U2.7 (OUT), U4.17 (GP13) |
| GP0 | Red bit 0 | R12.1, U4.1 (GP0) |
| GP1 | Red bit 1 | R13.1, U4.2 (GP1) |
| GP2 | Red bit 2 | R14.1, U4.4 (GP2) |
| RED | Red to the TV (resistor DAC) | R12.2, R13.2, R14.2, X1.15 (red) |
| GP3 | Green bit 0 | R15.1, U4.5 (GP3) |
| GP4 | Green bit 1 | R16.1, U4.6 (GP4) |
| GP5 | Green bit 2 | R17.1, U4.7 (GP5) |
| GRN | Green to the TV (resistor DAC) | R15.2, R16.2, R17.2, X1.11 (green) |
| GP6 | Blue bit 0 | R18.1, U4.9 (GP6) |
| GP7 | Blue bit 1 | R19.1, U4.10 (GP7) |
| GP8 | Blue bit 2 | R20.1, U4.11 (GP8) |
| BLU | Blue to the TV (resistor DAC) | R18.2, R19.2, R20.2, X1.7 (blue) |
| GP9 | Fast blanking drive | R21.1, U4.12 (GP9) |
| QB | Q1 base | Q1.B, R21.2 |
| QE | Q1 emitter | Q1.E, R22.1 |
| BLANK | Fast blanking to the TV | R22.2, X1.16 (fast blanking) |
| IRV | Filtered supply for the IR receiver | C5.1, C6.+, J5.3, R24.1 |
| GP14 | IR receiver output | J5.1, U4.19 (GP14) |
| GP15 | Reset button (internal pull-up) | SW1.3, U4.20 (GP15) |
| GP16 | Status light (PWM) | R27.2, U4.21 (GP16) |
| LEDR | Status light anode side | J4.2, R27.1 |
| AL | Audio left, player to TV | J2.1, X1.3 (audio out L) |
| AR | Audio right, player to TV | J3.2, X1.1 (audio out R) |
| AG | Audio ground (separate from GND) | J2.2, J3.1, X1.4 (audio GND) |
| VI | Video to the LM1881 input, AC-coupled by C12 | C12.2, U1.2 (CVIN) |
| CS | Composite sync from the LM1881 (5 V logic, active low) | Q2.E, U1.1 (CSOUT) |
| QB2 | Q2 base, held at about 2.5 V by R2/R3 | Q2.B, R2.2, R3.1 |
| RS | LM1881 timing (Rset) | C2.1, R1.1, U1.6 (RSET) |
| OE | Odd/even field from the LM1881 (5 V logic, high in odd fields) | R4.1, U1.7 (OEOUT) |
| QB3 | Q3 base | Q3.B, R4.2, R5.1 |
| FIELD | Field signal to the Pico (open collector, internal pull-up; low in odd fields) | Q3.C, U4.15 (GP11) |

**Not connected:** SW1.1, SW1.4, U1.3, U1.5, U2.5, U2.6, U4.3, U4.8, U4.13, U4.16, U4.18, U4.22, U4.24, U4.25, U4.26, U4.27, U4.29, U4.30, U4.31, U4.32, U4.33, U4.34, U4.35, U4.37, U4.39, X1.2, X1.6, X1.8, X1.10, X1.12, X1.20.

- Pico pins 3, 8, 13, 18 and 33 (AGND) are ground inside the Pico; the board
  grounds it through pins 23, 28 and 38 only.
- X1.2, X1.6 and X1.20 carry the TV's own outputs and must stay open.
- U1.3 and U1.5 are outputs that Line21 does not use; leave them open.

## SCART cable

A standard SCART cable crosses outputs and inputs; the other pins go straight.
Measured on one cable; check yours.

| Signal | Box socket X1 | TV socket |
|---|---|---|
| Video | 19 | 20 (video in) |
| Audio right | 1 | 2 (audio in R) |
| Audio left | 3 | 6 (audio in L) |
| Audio ground | 4 | 4 |
| Red, green, blue | 15, 11, 7 | 15, 11, 7 |
| Fast blanking | 16 | 16 |
| Ground | 5, 9, 13, 14, 17, 18, 21 | same |

## How the circuit works

1. **Video in and clamp.** The player's composite video goes from J1 straight to
   X1.19 and the TV (VIN). C3 couples it to VCL, where D1 clamps the sync tips
   about one diode drop below VREF (R9/R10 off +3.3 V, C4). R8 bleeds the node to
   GND.
2. **Sync separator.** R28 and C7 low-pass the clamped video (VF), as the LM1881
   data sheet suggests (620 Ω and 510 pF there). C12 couples it to the LM1881
   input (VI). R1 and C2 set the LM1881's timing.
3. **Sync to the Pico.** The LM1881's composite sync (CS, 5 V logic, low during
   sync) drives the emitter of Q2, whose base R2/R3 hold at about 2.5 V. CS low:
   Q2 conducts and pulls SYNC low. CS high (about 4.5 V): Q2 is off and R23 pulls
   SYNC up to +3.3 V. No 5 V reaches GP10. Pin 1 sinks less than 2 mA of the 5 mA
   the data sheet allows.
4. **Field signal.** The LM1881's odd/even output (OE, high in odd fields) drives
   Q3 through R4; R5 holds the base low otherwise. Q3 pulls GP11 low in odd
   fields, and the Pico's internal pull-up makes it high in even fields. The
   firmware trusts GP11 once it has alternated and agreed with its own measurement
   in 32 fields in a row. A transistor is used rather than a voltage divider
   because of the RP2350's GPIO erratum E9.
5. **Caption slicer.** U2 compares the unfiltered clamped video (VCL) with the
   RV1 threshold (TP3). Its output, with pull-up R11, goes to GP13, where the
   firmware reads line 21.
6. **Color output.** Three 3-bit resistor DACs (2.2 kΩ, 1 kΩ, 470 Ω from
   GP0–2, GP3–5, GP6–8) drive SCART red, green and blue into the TV's 75 Ω.
7. **Fast blanking.** GP9 drives the emitter follower Q1 through R21. R22 feeds
   SCART pin 16, so that the TV switches to RGB where Line21 draws.
8. **IR, button and status light.** U3 is fed from +3.3 V through R24 with C5/C6;
   its output goes to GP14. SW1 pulls GP15 to GND. GP16 drives the LED through R27.
9. **Power.** +5 V (Pico VBUS) feeds U1, U2, Q1 and the R2/R3 divider, decoupled
   by C8, C1 and C11. The Pico's 3V3(OUT) feeds the CC threshold, pull-ups, VREF
   and IR, decoupled by C9.
10. **Audio.** Left and right go from J2/J3 straight to X1.3/X1.1. Audio ground
    (X1.4) is kept separate from GND.

## Settings

| Point | Value | How |
|---|---|---|
| TP3 (RV1) | 1.35 V to start with | multimeter TP3 to TP1, then [fine-tuned on the dashboard](../../docs/quick-start.md#newly-built-board-adjust-rv1) with a disc playing |

The sync needs no setting: the LM1881 has a fixed threshold.

## Checks at the first power-up

With the LM1881 in its socket and a player connected, measured to TP1 (GND):

| Point | Expected |
|---|---|
| U1.8 | about 5 V |
| Q2.B | about 2.5 V (R2/R3) |
| SYNC (U4.14) | at most 3.3 V |
| FIELD (U4.15) | at most 3.3 V |
