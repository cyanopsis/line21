"""Pictures for the enclosure guide: four views that point out where every part sits.

    python guide_images.py [output folder]
"""
import os
import sys
import cadquery as cq
import enclosure as E
from render import render, label

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(E.HERE, '..', 'docs', 'images', 'enclosure')
TOP_C, PLATE_C, BOARD_C, PART_C, PICO_C = (0.80, 0.82, 0.86), (0.55, 0.58, 0.64), (0.25, 0.60, 0.33), (0.25, 0.25, 0.28), (0.35, 0.55, 0.80)
LED_C, WHITE_C, METAL_C = (0.92, 0.75, 0.15), (0.95, 0.95, 0.92), (0.75, 0.75, 0.78)
box, ycyl, xcyl = E.box, E.ycyl, E.xcyl
BLACK_C, RED_C, WHITE_W, YELLOW_C, BLUE_C = (0.13, 0.13, 0.14), (0.85, 0.12, 0.10), (0.96, 0.96, 0.94), (0.95, 0.80, 0.10), (0.20, 0.40, 0.85)

# Stand-ins for the board and its tall parts, and for the LED and the IR receiver in the front wall
bx1, by1 = E.BX0 + E.BOARD_L, E.BY0 + E.BOARD_W
board = box(E.BX0, bx1, E.BY0, by1, E.BOARD_Z, E.BOARD_TOP)
board = board.cut(cq.Workplane('XY').pushPoints(E.BOARD_HOLES).circle(1.2).extrude(E.BOARD_TOP + 1))
pico_x1 = bx1 - 4.0
pico = box(pico_x1 - 51, pico_x1, E.Y(28) - 1.3, E.Y(21) + 1.3, E.BOARD_TOP, E.BOARD_Z + 14)
usb_top = E.BOARD_TOP + E.USB_Z + 1.25
usb = box(pico_x1 - 5, pico_x1 + 1.0, E.USB_Y - 4, E.USB_Y + 4, usb_top - 2.5, usb_top)
tall = box(pico_x1 - 14, pico_x1 - 9, E.USB_Y - 2.5, E.USB_Y + 2.5, E.BOARD_Z + 14, E.PLATE + 24)
sw = box(E.SW_X - 6, E.SW_X + 6, E.SW_Y - 6, E.SW_Y + 6, E.BOARD_TOP, E.BOARD_TOP + 3.6)
sw = sw.union(cq.Workplane('XY').workplane(offset=E.BOARD_TOP).center(E.SW_X, E.SW_Y).circle(1.75).extrude(E.SW_TOP - E.BOARD_TOP))
scart = box(E.SC_XMIN + 1, E.SC_XMAX - 1, by1 - 14, E.OUT_D + 1.0, E.BOARD_TOP, E.BOARD_Z + 18.3)
scart = scart.union(box(E.SC_XC - 34, E.SC_XC + 34, E.OUT_D - E.WALL - 2.5, E.OUT_D - E.WALL, E.SCART_SCREW_Z - 4.5, E.SCART_SCREW_Z + 4.5))
led = ycyl(E.LED_X, E.PORT_Z, E.LED_D, E.WALL + 2.5, E.WALL + 7.6).union(cq.Workplane('XY').sphere(2.5).translate((E.LED_X, E.WALL + 2.5, E.PORT_Z)))
led = led.union(ycyl(E.LED_X, E.PORT_Z, E.FLANGE_D, E.WALL + 7.6, E.WALL + 8.6))
ir = box(E.IR_X - E.IR_W/2, E.IR_X + E.IR_W/2, E.WALL + 1.8, E.WALL + E.IR_T, E.PORT_Z - E.IR_H/2, E.PORT_Z + E.IR_H/2)
ir = ir.union(cq.Workplane('XY').sphere(2.0).translate((E.IR_X, E.WALL + 2.0, E.PORT_Z)))
# LED: two short legs straight back, then its cable
led_back = E.WALL + 8.6
led_legs = box(E.LED_X - 1.5, E.LED_X - 1.0, led_back, led_back + 4, E.PORT_Z - 0.25, E.PORT_Z + 0.25)
led_legs = led_legs.union(box(E.LED_X + 1.0, E.LED_X + 1.5, led_back, led_back + 4, E.PORT_Z - 0.25, E.PORT_Z + 0.25))
led_wires = [(ycyl(E.LED_X - 1.25, E.PORT_Z, 1.3, led_back + 3, led_back + 14), RED_C),
             (ycyl(E.LED_X + 1.25, E.PORT_Z, 1.3, led_back + 3, led_back + 14), BLACK_C)]
# IR receiver: three short legs out of the slot's open end, bent toward the inside of the enclosure.
# Seen from the front, dome toward you: output, ground, supply.
ir_y = E.WALL + 3.6
ir_z0 = E.PORT_Z - E.IR_BLOCK_DOWN - 1.2      # just outside the slot's open end
ir_legs, ir_wires = None, []
for dx, c in ((-1.9, BLUE_C), (0, BLACK_C), (1.9, RED_C)):
    leg = box(E.IR_X + dx - 0.25, E.IR_X + dx + 0.25, ir_y - 0.25, ir_y + 0.25, ir_z0, E.PORT_Z - E.IR_H/2)
    leg = leg.union(box(E.IR_X + dx - 0.25, E.IR_X + dx + 0.25, ir_y - 0.25, ir_y + 5, ir_z0 - 0.5, ir_z0))
    ir_wires.append((ycyl(E.IR_X + dx, ir_z0 - 0.25, 1.3, ir_y + 4, ir_y + 15), c))
    ir_legs = leg if ir_legs is None else ir_legs.union(leg)
# RCA jacks for panel mounting: collar and barrel outside, thread with a nut inside, two wires each.
# Seen from outside with the enclosure on the table, left to right: red, white, yellow.
xi = E.OUT_W - E.WALL
rca, rca_rings, rca_wires = None, [], []
for y, c in zip(E.RCA_Y, (RED_C, WHITE_W, YELLOW_C)):
    j = xcyl(y, E.PORT_Z, 8.3, E.OUT_W + 2, E.OUT_W + 10)
    j = j.union(xcyl(y, E.PORT_Z, 6.0, xi - 8, E.OUT_W))
    j = j.union(cq.Workplane('YZ').workplane(offset=xi - 2).center(y, E.PORT_Z).polygon(6, 10.5).extrude(2))
    j = j.union(xcyl(y, E.PORT_Z, 2.0, xi - 11, xi - 8))
    j = j.union(box(xi - 11, xi - 2, y - 0.3, y + 0.3, E.PORT_Z + 3, E.PORT_Z + 6))
    rca_rings.append((xcyl(y, E.PORT_Z, 10.0, E.OUT_W, E.OUT_W + 2), c))
    rca_wires.append((xcyl(y, E.PORT_Z, 1.3, xi - 22, xi - 10), c))
    rca_wires.append((xcyl(y, E.PORT_Z + 4.5, 1.3, xi - 22, xi - 10), BLACK_C))
    rca = j if rca is None else rca.union(j)
# M3 inserts in the corner posts, drawn a little proud of the posts so that they show
BRASS_C = (0.80, 0.60, 0.22)
inserts = (cq.Workplane('XY').workplane(offset=E.PLATE - 0.2).pushPoints(E.CORNERS).circle(2.3).circle(1.25).extrude(5.9))
panel = [(inserts, BRASS_C), (led, LED_C), (led_legs, METAL_C), (ir, PART_C), (ir_legs, METAL_C), (rca, METAL_C)] + led_wires + ir_wires + rca_rings + rca_wires
inside = [(board, BOARD_C), (pico, PICO_C), (usb, METAL_C), (tall, WHITE_C), (sw, PART_C), (scart, PART_C)]
whole = [(E.shell, TOP_C), (E.bottom, PLATE_C)] + inside + [(led, LED_C), (ir, PART_C), (rca, METAL_C)] + rca_rings

os.makedirs(OUT, exist_ok=True)


def save(im, name):
    im.save(os.path.join(OUT, name))


im, P = render(whole, (-0.55, 1, -0.5), (0, 0, 1), size=(1700, 1000), head=20)
label(im, P, (E.IR_X, 0, E.PORT_Z), 'IR receiver', (-130, -250))
label(im, P, (E.LED_X, 0, E.PORT_Z), 'LED', (-10, -290))
label(im, P, (E.SW_X, E.SW_Y, E.OUT_H), 'paper clip hole above the button', (-120, -170))
label(im, P, (E.NX, E.USB_Y, E.BOARD_TOP + E.USB_Z), 'niche for the Pico\'s USB socket', (-200, 250))
label(im, P, (E.OUT_W, E.RCA_Y[1], E.PORT_Z), 'RCA jacks: red, white, yellow', (-200, 230))
label(im, P, (70, E.OUT_D/2, E.OUT_H), 'top part', (120, -330))
label(im, P, (25, 0, E.PLATE/2), 'bottom plate', (-330, 120))
save(im, 'enclosure-1-front.png')

im, P = render(whole, (0.5, -1, -0.5), (0, 0, 1), size=(1700, 1000), head=20)
label(im, P, (E.SC_XC, E.OUT_D, E.SC_ZMAX - 4), 'SCART socket', (-200, -330))
label(im, P, (E.SC_XC - 29, E.OUT_D + 1, E.SCART_SCREW_Z + 3), 'two screws into the SCART socket', (-80, 250))
label(im, P, (E.SC_XC, E.OUT_D, E.PLATE + 3), 'tongue on the bottom plate', (-420, 150))
label(im, P, (E.SW_X, E.SW_Y, E.OUT_H), 'paper clip hole above the button', (60, -230))
save(im, 'enclosure-2-back.png')

im, P = render([(E.bottom, PLATE_C)] + inside, (-0.55, 1, -0.75), (0, 0, 1), size=(1700, 1000), head=20)
label(im, P, (E.BOARD_HOLES[0][0], E.BOARD_HOLES[0][1], E.BOARD_TOP), 'board on four posts, 4 x M2 x 6', (-330, 130))
label(im, P, (E.SW_X, E.SW_Y, E.SW_TOP), 'button', (-250, -150))
label(im, P, (pico_x1 - 30, E.USB_Y, E.BOARD_Z + 14), 'Pico', (-330, -230))
label(im, P, (pico_x1, E.USB_Y, usb_top), 'USB socket', (40, -260))
label(im, P, (E.OUT_W - 4, E.USB_Y, E.NICHE_FLOOR_Z), 'block under the USB niche', (70, 130))
label(im, P, (E.SC_XC, by1 - 5, E.BOARD_Z + 18.3), 'SCART socket', (-80, -200))
label(im, P, (E.CORNERS[1][0], E.CORNERS[1][1], E.PLATE), 'hole for an M3 screw in each corner', (-420, 90))
label(im, P, (E.OUT_W - E.WALL - 1, 60, E.PLATE + E.LIP_H), 'lip that centers the top part', (60, 60))
save(im, 'enclosure-3-bottom-plate.png')

im, P = render([(E.shell, TOP_C)] + panel, (0.45, -1, 0.9), (0, 0, -1), size=(1700, 1150), head=20)
label(im, P, (E.SW_X, E.SW_Y, E.TUBE_END), 'tube that guides the paper clip to the button', (-80, -250))
label(im, P, (E.LED_X, E.WALL + 5, E.PORT_Z - 4.5), 'LED in its slot', (150, -200))
label(im, P, (E.IR_X, E.WALL + 4, E.PORT_Z - 5.5), 'IR receiver in its slot, legs bent inward', (60, -300))
label(im, P, (E.NX - 1, E.USB_Y, E.PLATE), 'USB niche', (-330, -90))
label(im, P, (E.CORNERS[2][0], E.CORNERS[2][1], E.PLATE), 'corner post with an M3 insert, four in all', (-160, 130))
label(im, P, (E.OUT_W - 1, E.RCA_Y[1], E.PORT_Z), 'RCA jacks: red next to the USB niche,\nthen white and yellow', (-420, 130))
label(im, P, (E.SC_XC, E.OUT_D - 1, E.SC_ZMAX - 5), 'SCART opening', (-120, 200))
save(im, 'enclosure-4-top-part.png')
print('done', OUT)
