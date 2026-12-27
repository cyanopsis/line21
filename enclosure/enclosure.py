# Line21 enclosure for the Rev B board, CadQuery script.
#
# Two parts. The bottom plate carries the board on low posts. The top part (top and walls, open at
# the bottom) goes on from above and is screwed to the plate with four M3 from below, into brass
# inserts in posts in its corners. The top part is printed top down, so everything that hangs from
# the top (posts, the USB niche, the guide tube, the LED and IR slots) needs no support.
#
# The board lies with its column-30 edge at the front and the SCART connector (column 1) at the
# back. Seen from the front, row A with the Pico's USB socket is on the right.
#
# Run:  python enclosure.py [out_dir]   -> enclosure_top and enclosure_bottom, as STEP and STL
# Coordinates: x from the left side (seen from the front), y from the front, z from under the
# bottom plate. All sizes in mm.
import os, json
import cadquery as cq

HERE = os.path.dirname(os.path.abspath(__file__))

# ---------- Board ----------
BOARD_L, BOARD_W, BOARD_T = 120.0, 80.0, 1.52      # along x, along y, thickness
HOLE_CC_X, HOLE_CC_Y = 115.5, 75.5                 # board posts center to center: the board's holes are 114.5 x 74.5, and a printed plate shrinks about 1 mm
PITCH = 2.54

# ---------- Enclosure ----------
WALL = 2.0
TOP = 2.0
PLATE = 4.0
GAP_LEFT, GAP_RIGHT, GAP_FRONT, GAP_BACK = 9.0, 9.0, 2.0, 4.0   # board to wall; back = the wall rests against the SCART connector's screw ears; the sides give the corner posts room beside the board posts
STANDOFF = 5.0        # board underside above the plate (an M2 x 6 screw reaches 4.5 mm into the post)
INNER_H = 26.0        # plate to the inside of the top: the tallest part (on the Pico) reaches 24 mm
INSERT_D = 4.2        # hole for an M3 brass insert, outside diameter 4.6 mm (tight, melted in)
INSERT_DEPTH = 6.0    # insert length (up to 5.7 mm) + clearance
BOARD_POST_HOLE = 1.9 # M2 screwed straight into the plastic
LEAD_IN, LEAD_IN_DEPTH = 0.4, 1.0   # the hole is this much wider at the top, tapering over this depth, to guide the screw
BOARD_POST_D = 6.0
CORNER_POST_D = 8.0
CORNER_IN = 3.5       # corner post center from the inner wall faces
SCREW_CLEAR = 3.4     # M3 clearance
SCREW_TIP_D = 3.2     # free hole beyond the insert for the screw tip
HEAD_D, HEAD_DEPTH = 6.2, 2.2   # counterbore for an M3 screw with a 2 mm head; leaves 1.8 mm of plate under the head
EDGE_R = 1.5          # rounding of the top and bottom outer edges (the vertical corners are 3 mm)
LIP_H, LIP_W, LIP_GAP = 2.0, 1.6, 0.3   # locating lip on the plate, inside the walls

IN_W = GAP_LEFT + BOARD_L + GAP_RIGHT
IN_D = GAP_FRONT + BOARD_W + GAP_BACK
OUT_W, OUT_D = IN_W + 2*WALL, IN_D + 2*WALL
BOARD_Z = PLATE + STANDOFF
BOARD_TOP = BOARD_Z + BOARD_T
INNER_TOP = PLATE + INNER_H
OUT_H = INNER_TOP + TOP

BX0, BY0 = WALL + GAP_LEFT, WALL + GAP_FRONT       # the board's front left corner
def X(r):  return BX0 + BOARD_L - (BOARD_L/2 + (r - 22)*PITCH)     # row 1-43 (A-r); the grid is taken as centered on the board
def Y(c):  return BY0 + BOARD_W - (BOARD_W/2 + (c - 15.5)*PITCH)   # column 1-30

# ---------- Connectors ----------
# SCART in the back wall: an opening in the connector's shape. The connector's screw ears sit 3 mm
# behind the collar's front and rest against the inside of the wall, so the collar sticks out 1 mm.
# The connector is screwed on from outside through the ears. The opening continues as a narrower slot down to the
# edge; a tongue on the bottom plate fills the slot. The top part is tilted on, SCART side first.
SCART_X = X((6.4 + 24.6)/2)
SCART_TOP = 18.3 + 0.5 - BOARD_T  # top of the opening above the board's top side (the collar's top is 18.3 mm above the underside, + 0.5)
SCART_SCREW_CC = 58.0
SCART_SCREW_D = 3.8
SCART_SCREW_Z = BOARD_TOP + 9.0   # the connector's screw holes above the board's top side
SCART_BOSS_D, SCART_BOSS_H = 9.0, 1.0    # a low cone around each screw hole on the outside, so the wall is not printed as short loose lines there
SCART_EXTRA_W = 0.5
SCART_EXTRA_H = 0.5
# USB: the Pico's socket faces the right wall. The wall steps in around it as a niche under the top,
# which stays a plain rectangle. A block on the bottom plate fills the niche from below.
USB_Y = Y(24.5)
USB_W, USB_H = 12.5, 8.5       # plug housing 11 x 7 mm + clearance
USB_Z = 13.5                   # center above the board's top side: the socket is 2.5 mm high with its top 14.8 mm above the board
NICHE_W = 21.5
NICHE_CLEAR = 1.0              # between the niche's wall and the board's edge
NICHE_FLOOR_BELOW = 3.0        # the floor is this far below the USB hole
NICHE_FLOOR_GAP = 0.2
NICHE_DEPTH = GAP_RIGHT - NICHE_CLEAR
# The openings in the walls sit at about two thirds of the height, well above the board
PORT_Z = 21.3
# RCA panel jacks in the right wall, behind the niche: audio right, audio left, video
RCA_Y = [43.0, 57.0, 71.0]
RCA_D = 6.4                    # thread 6.1 mm
# Front: the IR receiver and the 5 mm LED are on wires. Each sits behind the wall in a block from
# the top with a slot that is open toward the bottom plate; a groove grips the LED's flange.
IR_X, LED_X = 20.0, 34.0
IR_HOLE_D, LED_HOLE_D = 5.0, 2.5      # the IR hole is as wide as the receiver, so its pocket does not show
LED_D, LED_LEN, FLANGE_D, FLANGE_T = 5.0, 8.6, 5.8, 1.0
FIT = 0.2
LED_BLOCK_W, LED_BLOCK_L, LED_BLOCK_DOWN = 9.2, 10.6, 4.5
IR_W, IR_T, IR_H = 5.0, 4.8, 7.0       # receiver: width, thickness with its dome, height
IR_POCKET_T = IR_T + FIT               # front to back
IR_POCKET_H = 8.0 + FIT                # from the receiver's lower end up: 1 mm more than the receiver, so that it goes all the way in
IR_BLOCK_W, IR_BLOCK_L, IR_BLOCK_DOWN = IR_W + FIT + 4.8, IR_POCKET_T + 2.0, 5.5
# Button SW1: a paper clip hole in the top and a tube that guides the clip down to the button
SW_X, SW_Y, SW_D = BX0 + 19.4, BY0 + BOARD_W - 17.0, 2.5   # the button's center from the board's left and back edges
SW_TOP = PLATE + 14.0          # top of the button
TUBE_OD, TUBE_ID, TUBE_GAP = 7.0, 3.0, 2.0
TUBE_ROOT_D, TUBE_ROOT_H = 10.0, 3.0   # the tube is wider where it meets the top

CORNERS = [(WALL + CORNER_IN, WALL + CORNER_IN), (OUT_W - WALL - CORNER_IN, WALL + CORNER_IN),
           (WALL + CORNER_IN, OUT_D - WALL - CORNER_IN), (OUT_W - WALL - CORNER_IN, OUT_D - WALL - CORNER_IN)]
HX, HY = (BOARD_L - HOLE_CC_X)/2, (BOARD_W - HOLE_CC_Y)/2
BOARD_HOLES = [(BX0 + HX, BY0 + HY), (BX0 + BOARD_L - HX, BY0 + HY),
               (BX0 + HX, BY0 + BOARD_W - HY), (BX0 + BOARD_L - HX, BY0 + BOARD_W - HY)]


def box(x0, x1, y0, y1, z0, z1):
    return cq.Workplane('XY').box(x1 - x0, y1 - y0, z1 - z0, centered=False).translate((x0, y0, z0))

def ycyl(x, z, d, y0, y1):
    """Cylinder along y."""
    return cq.Workplane('XZ').workplane(offset=-y1).center(x, z).circle(d/2).extrude(y1 - y0)

def xcyl(y, z, d, x0, x1):
    """Cylinder along x."""
    return cq.Workplane('YZ').workplane(offset=x0).center(y, z).circle(d/2).extrude(x1 - x0)

def widen(u):
    return u + SCART_EXTRA_W if u > 0 else u - SCART_EXTRA_W

def heighten(v, h):
    return v + SCART_EXTRA_H if v > h/2 else v - SCART_EXTRA_H

def scart_outline():
    """The opening seen along y as (x, z). The outline in the file is upside down and has its slanted
    side at negative u: flip it so it is widest at the top, slanted side toward row A (larger x)."""
    d = json.load(open(os.path.join(HERE, 'scart_opening.json')))
    h = d['height']
    z0 = BOARD_TOP + SCART_TOP - h
    return [(SCART_X - widen(u), z0 + heighten(h - v, h)) for u, v in d['points'][:-1]]


# ---------- Top part ----------
H = INNER_TOP - PLATE
shell = (box(0, OUT_W, 0, OUT_D, PLATE, OUT_H).edges('|Z').fillet(3.0).faces('>Z').edges().fillet(EDGE_R))
shell = shell.cut(box(WALL, OUT_W - WALL, WALL, OUT_D - WALL, PLATE, INNER_TOP))
# corner posts with the insert from below, joined to the two walls of their corner
shell = shell.union(cq.Workplane('XY').workplane(offset=PLATE).pushPoints(CORNERS).circle(CORNER_POST_D/2).extrude(H + 0.01))
for cx, cy in CORNERS:
    fx0, fx1 = sorted((cx, WALL - 0.01 if cx < OUT_W/2 else OUT_W - WALL + 0.01))
    fy0, fy1 = sorted((cy, WALL - 0.01 if cy < OUT_D/2 else OUT_D - WALL + 0.01))
    shell = shell.union(box(fx0, fx1, fy0, fy1, PLATE, INNER_TOP + 0.01))
# USB niche: cut the space out of the right wall (not out of the top) and build its three walls
NICHE_Y0, NICHE_Y1 = USB_Y - NICHE_W/2, USB_Y + NICHE_W/2
NX = OUT_W - NICHE_DEPTH                   # outside face of the niche's inner wall
shell = shell.cut(box(NX, OUT_W + 1, NICHE_Y0, NICHE_Y1, PLATE - 1, INNER_TOP))
shell = shell.union(box(NX - WALL, NX, NICHE_Y0 - WALL, NICHE_Y1 + WALL, PLATE, INNER_TOP + 0.01))
for y in (NICHE_Y0 - WALL, NICHE_Y1):
    shell = shell.union(box(NX - WALL, OUT_W - WALL + 0.01, y, y + WALL, PLATE, INNER_TOP + 0.01))
# the niche's inner wall runs straight on to the front wall: the corner in front of the niche is one
# solid block around the corner post, with a square inner corner
shell = shell.union(box(NX - WALL, OUT_W - WALL + 0.01, WALL - 0.01, NICHE_Y0 - WALL + 0.01, PLATE, INNER_TOP + 0.01))
shell = shell.cut(cq.Workplane('XY').workplane(offset=PLATE - 0.01).pushPoints(CORNERS).circle(INSERT_D/2).extrude(INSERT_DEPTH))
shell = shell.cut(cq.Workplane('XY').workplane(offset=PLATE).pushPoints(CORNERS).circle(SCREW_TIP_D/2).extrude(INSERT_DEPTH + 4))
shell = shell.cut(box(NX - WALL - 1, NX + 1, USB_Y - USB_W/2, USB_Y + USB_W/2, BOARD_TOP + USB_Z - USB_H/2, BOARD_TOP + USB_Z + USB_H/2))
# SCART: the opening, the slot down to the edge and the flange screw holes
pts = scart_outline()
xs = [p[0] for p in pts]; zs = [p[1] for p in pts]
SC_XMIN, SC_XMAX, SC_ZMIN, SC_ZMAX = min(xs), max(xs), min(zs), max(zs)
SC_XC = (SC_XMIN + SC_XMAX)/2
shell = shell.cut(cq.Workplane('XZ').workplane(offset=-(OUT_D + 1)).polyline(pts).close().extrude(WALL + 2))
def x_extent(z):
    """Where the outline crosses height z: (smallest x, largest x)."""
    at = [x1 + (x2 - x1)*(z - z1)/(z2 - z1) for (x1, z1), (x2, z2) in zip(pts, pts[1:] + pts[:1])
          if z1 != z2 and min(z1, z2) <= z <= max(z1, z2)]
    return min(at), max(at)
slot_top = SC_ZMIN + 3.2          # above the rounded bottom corners
SLOT_X0, SLOT_X1 = x_extent(slot_top)
shell = shell.cut(box(SLOT_X0, SLOT_X1, OUT_D - WALL - 1, OUT_D + 1, PLATE - 1, slot_top))
for dx in (-SCART_SCREW_CC/2, SCART_SCREW_CC/2):
    # the cone's 45 degree side prints without support
    shell = shell.union(cq.Workplane('XY').add(cq.Solid.makeCone(SCART_BOSS_D/2, SCART_BOSS_D/2 - SCART_BOSS_H, SCART_BOSS_H,
                        cq.Vector(SC_XC + dx, OUT_D - 0.01, SCART_SCREW_Z), cq.Vector(0, 1, 0))))
    shell = shell.cut(ycyl(SC_XC + dx, SCART_SCREW_Z, SCART_SCREW_D, OUT_D - WALL - 1, OUT_D + SCART_BOSS_H + 1))
# RCA in the right wall
for y in RCA_Y:
    shell = shell.cut(xcyl(y, PORT_Z, RCA_D, OUT_W - WALL - 1, OUT_W + 1))
# LED: a block from the top with a slot open downward and a groove for the flange
d = LED_D + FIT
z_open = PORT_Z - LED_BLOCK_DOWN
blk = box(LED_X - LED_BLOCK_W/2, LED_X + LED_BLOCK_W/2, WALL - 0.01, WALL + LED_BLOCK_L, z_open, INNER_TOP + 0.01)
blk = blk.cut(ycyl(LED_X, PORT_Z, d, WALL - 1, WALL + LED_BLOCK_L + 1))
blk = blk.cut(box(LED_X - d/2, LED_X + d/2, WALL - 1, WALL + LED_BLOCK_L + 1, z_open - 1, PORT_Z))
g0, g1 = WALL + LED_LEN - FLANGE_T - 0.15, WALL + LED_LEN + 0.15
gd = FLANGE_D + 2*FIT
blk = blk.cut(ycyl(LED_X, PORT_Z, gd, g0, g1)).cut(box(LED_X - gd/2, LED_X + gd/2, g0, g1, z_open - 1, PORT_Z))
shell = shell.union(blk).cut(ycyl(LED_X, PORT_Z, LED_HOLE_D, -1, WALL + 0.5))
# IR: a square pocket open downward, the receiver's front against the wall; the dome looks out
# through the hole. The dome is taken to sit at the middle of the receiver's height.
z_open = PORT_Z - IR_BLOCK_DOWN
blk = box(IR_X - IR_BLOCK_W/2, IR_X + IR_BLOCK_W/2, WALL - 0.01, WALL + IR_BLOCK_L, z_open, INNER_TOP + 0.01)
blk = blk.cut(box(IR_X - (IR_W + FIT)/2, IR_X + (IR_W + FIT)/2, WALL - 1, WALL + IR_POCKET_T, z_open - 1, PORT_Z - IR_H/2 + IR_POCKET_H))
shell = shell.union(blk).cut(ycyl(IR_X, PORT_Z, IR_HOLE_D, -1, WALL + 0.5))
# guide tube for the paper clip, wider at its root
TUBE_END = SW_TOP + TUBE_GAP
tube = cq.Workplane('XY').workplane(offset=TUBE_END).center(SW_X, SW_Y).circle(TUBE_OD/2).extrude(INNER_TOP - TUBE_END + 0.01)
tube = tube.union(cq.Workplane('XY').add(cq.Solid.makeCone(TUBE_OD/2, TUBE_ROOT_D/2, TUBE_ROOT_H + 0.01,
                  cq.Vector(SW_X, SW_Y, INNER_TOP - TUBE_ROOT_H), cq.Vector(0, 0, 1))))
shell = shell.union(tube)
shell = shell.cut(cq.Workplane('XY').workplane(offset=TUBE_END - 1).center(SW_X, SW_Y).circle(TUBE_ID/2).extrude(INNER_TOP - TUBE_END + 1))
shell = shell.cut(cq.Workplane('XY').center(SW_X, SW_Y).circle(SW_D/2).extrude(OUT_H + 1))

# ---------- Bottom plate ----------
bottom = box(0, OUT_W, 0, OUT_D, 0, PLATE).edges('|Z').fillet(3.0).faces('<Z').edges().fillet(EDGE_R)
# locating lip inside the walls, broken at the corner posts and at the niche
lip = box(WALL + LIP_GAP, OUT_W - WALL - LIP_GAP, WALL + LIP_GAP, OUT_D - WALL - LIP_GAP, PLATE, PLATE + LIP_H)
lip = lip.cut(box(WALL + LIP_GAP + LIP_W, OUT_W - WALL - LIP_GAP - LIP_W, WALL + LIP_GAP + LIP_W, OUT_D - WALL - LIP_GAP - LIP_W, PLATE, PLATE + LIP_H))
lip = lip.cut(cq.Workplane('XY').workplane(offset=PLATE).pushPoints(CORNERS).circle(CORNER_POST_D/2 + 0.4).extrude(LIP_H))
for cx, cy in CORNERS:
    fx0, fx1 = sorted((cx, 0 if cx < OUT_W/2 else OUT_W)); fy0, fy1 = sorted((cy, 0 if cy < OUT_D/2 else OUT_D))
    lip = lip.cut(box(fx0 - 0.4, fx1 + 0.4, fy0 - 0.4, fy1 + 0.4, PLATE, PLATE + LIP_H))
lip = lip.cut(box(NX - WALL - 0.4, OUT_W, NICHE_Y0 - WALL - 0.4, NICHE_Y1 + WALL + 0.4, PLATE - 0.5, PLATE + LIP_H + 0.5))
bottom = bottom.union(lip)
# block that fills the niche from below; its top is the niche's floor
NICHE_FLOOR_Z = BOARD_TOP + USB_Z - USB_H/2 - NICHE_FLOOR_BELOW
bottom = bottom.union(box(NX + NICHE_FLOOR_GAP, OUT_W, NICHE_Y0 + NICHE_FLOOR_GAP, NICHE_Y1 - NICHE_FLOOR_GAP, PLATE - 0.01, NICHE_FLOOR_Z))
# tongue that fills the SCART slot under the connector, flush with the outside of the wall and
# joined to the lip behind it
bottom = bottom.union(box(SLOT_X0 + 0.3, SLOT_X1 - 0.3, OUT_D - WALL, OUT_D, PLATE - 0.01, SC_ZMIN))
bottom = bottom.union(box(SLOT_X0 + 0.3, SLOT_X1 - 0.3, OUT_D - WALL - LIP_GAP - 0.01, OUT_D - WALL + 0.01, PLATE - 0.01, PLATE + LIP_H))
# board posts, M2 straight into the plastic
bottom = bottom.union(cq.Workplane('XY').workplane(offset=PLATE - 0.01).pushPoints(BOARD_HOLES).circle(BOARD_POST_D/2).extrude(STANDOFF + 0.01))
bottom = bottom.cut(cq.Workplane('XY').workplane(offset=1.0).pushPoints(BOARD_HOLES).circle(BOARD_POST_HOLE/2).extrude(BOARD_Z))
for hx, hy in BOARD_HOLES:
    bottom = bottom.cut(cq.Workplane('XY').add(cq.Solid.makeCone(BOARD_POST_HOLE/2, (BOARD_POST_HOLE + LEAD_IN)/2, LEAD_IN_DEPTH + 0.01,
                        cq.Vector(hx, hy, BOARD_Z - LEAD_IN_DEPTH), cq.Vector(0, 0, 1))))
# nothing on the plate may stand where the solid corner in front of the niche comes down: the lip
# ends there and the board post beside it gets a flat side
bottom = bottom.cut(box(NX - WALL - 0.4, OUT_W, 0, NICHE_Y0, PLATE, BOARD_Z + 1))
# corner screw holes with recessed heads
bottom = bottom.cut(cq.Workplane('XY').pushPoints(CORNERS).circle(SCREW_CLEAR/2).extrude(PLATE + 1))
bottom = bottom.cut(cq.Workplane('XY').workplane(offset=-0.01).pushPoints(CORNERS).circle(HEAD_D/2).extrude(HEAD_DEPTH))

if __name__ == '__main__':
    import sys
    out = sys.argv[1] if len(sys.argv) > 1 else HERE
    os.makedirs(out, exist_ok=True)
    name = 'enclosure'
    cq.exporters.export(shell, os.path.join(out, f'{name}_top.step'))
    cq.exporters.export(bottom, os.path.join(out, f'{name}_bottom.step'))
    # the top part is printed top down
    top_print = shell.rotate((0, 0, 0), (1, 0, 0), 180).translate((0, OUT_D, OUT_H))
    cq.exporters.export(top_print, os.path.join(out, f'{name}_top.stl'), tolerance=0.02, angularTolerance=0.1)
    cq.exporters.export(bottom, os.path.join(out, f'{name}_bottom.stl'), tolerance=0.02, angularTolerance=0.1)
    print(f'Outside {OUT_W:.1f} x {OUT_D:.1f} x {OUT_H:.1f} mm (plate {PLATE} + top part {OUT_H - PLATE:.1f})')
    print(f'Screws: board 4 x M2 x 6, plate 4 x M3 with a 2 mm head, SCART connector 2 x 3 x 10 self-tapping from outside. '
          f'SCART opening z {SC_ZMIN:.1f}-{SC_ZMAX:.1f}, screws z {SCART_SCREW_Z:.1f}; openings at z {PORT_Z}')
