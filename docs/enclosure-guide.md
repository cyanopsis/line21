<picture>
  <source media="(prefers-color-scheme: dark)" srcset="images/line21_logo_dark.svg">
  <img src="images/line21_logo_light.svg" alt="Line21" width="240">
</picture>

# Enclosure Guide

An optional 3D-printed enclosure for the Line21 board, 142 × 90 × 32 mm. The board is
screwed to the **bottom plate**. The **top part** goes on from above and holds the RCA
jacks, the LED and the IR receiver.

It fits a board built as in the [Assembly Guide](assembly-guide.md). SCART sockets differ
between models, so check yours against the opening before you print.

## Parts

| Qty | Part | For |
|---|---|---|
| 1 | Bottom plate, [`enclosure_bottom.stl`](../enclosure/enclosure_bottom.stl) | |
| 1 | Top part, [`enclosure_top.stl`](../enclosure/enclosure_top.stl) | |
| 4 | M2 × 6 screw | board, straight into the plastic |
| 4 | M3 heat-set insert, 4.6 mm wide, up to 5.7 mm long | corner posts of the top part |
| 4 | M3 × 8 screw, head up to 2 mm high (M3 × 6 to M3 × 10 fit) | bottom plate |
| 2 | Self-tapping screw 3 × 10, pan head | SCART socket |
| | Glue | LED and IR receiver |

The RCA jacks, the LED and the IR receiver are in the [bill of materials](bom.md).

## The enclosure

<p align="center"><img src="images/enclosure/enclosure-1-front.png" alt="The closed enclosure from the front right, RCA jacks red, white and yellow" width="760"></p>

<p align="center"><img src="images/enclosure/enclosure-2-back.png" alt="The closed enclosure from the back, with the SCART socket and its two screws" width="760"></p>

<p align="center"><img src="images/enclosure/enclosure-3-bottom-plate.png" alt="The bottom plate with the board on its four posts" width="760"></p>

<p align="center"><img src="images/enclosure/enclosure-4-top-part.png" alt="The top part from inside, lying top down, with the M3 inserts, the RCA jacks, the LED and the IR receiver in place and their wires in color" width="760"></p>

## Assembly

1. Melt the four M3 inserts into the corner posts of the top part.
2. Mount the RCA jacks. Push the LED and the IR receiver into their slots and fix each
   with a dab of glue. Keep their legs short, and bend the legs of the IR receiver
   inward.
3. Screw the board to the bottom plate with four M2 × 6.
4. Plug the cables into J1–J5.
5. Tilt the top part on, SCART side first. It does not go straight down over the SCART
   socket.
6. Screw the SCART socket to the back wall with two 3 × 10, and the bottom plate to the
   top part with four M3 × 8.

## Changing the design

The enclosure is a [CadQuery](https://cadquery.readthedocs.io/) script,
[`enclosure/enclosure.py`](../enclosure/enclosure.py), with every measurement named at
the top. The STL and STEP files are generated from it.
