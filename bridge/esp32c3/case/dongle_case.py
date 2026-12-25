"""In-line 3DS -> MIDI dongle case for an ESP32-C3 SuperMini.  All sizes in mm.
  python dongle_case.py                build: STEP + STL of body and lid, assembly STEP
  python dongle_case.py --check1       fit: solids, files, interference, plugs      (run after a build)
  python dongle_case.py --check2       walls, overhangs, screws, tab
  python dongle_case.py --check3       assembly order
  python dongle_case.py --draw         the pictures (small numpy painter, one process, no GPU)
Print: PETG or PLA, 0.2 mm layers, 0.4 nozzle, no supports, both parts as exported (the lid lies on its outer face); light colour for the lid.
Frame: x = 0 is the 3DS end, x = L the output end, USB-C looks to -y, z = 0 is the underside.
Assembly order: wires on the jacks -> jacks in from above, long lug up (the lid ribs hold it), nuts on -> board down into its slot -> lid hook in, lid down -> two screws from below."""
import copy, os, sys
from math import cos, radians, sin, sqrt
import numpy as np
from build123d import *

HERE = os.path.dirname(os.path.abspath(__file__))
# ---------------- ESP32-C3 SuperMini (22.52 x 18.00, pad rows 15.24 apart; the rest scaled off the
# dimension drawing at mischianti.org "ESP32-C3-SuperMini-Size"; heights (PCB_T, BTN_H, USB_H) are in no drawing; clones vary: MEASURE YOURS)
PCB_L, PCB_W, PCB_T = 22.52, 18.0, 1.2      # L runs along y here, USB edge at -y
USB_W, USB_H, USB_LEN, USB_OUT = 8.94, 3.2, 7.5, 1.45   # USB-C shell, USB_OUT = overhang past the board edge
PIN_FIRST, PIN_PITCH, PIN_EDGE = 1.55, 2.54, 1.38       # first pad from the USB edge, pitch, pad centre from the long edge
BOOT_U, BOOT_V = 8.8, 11.9                  # BOOT plunger from the USB edge / from the board edge with 5V, G, 3.3, 4, 3, 2, 1, 0
RST_U, RST_V = 8.8, 6.3
LED_U, LED_V = 11.1, 4.45                   # blue LED on GPIO8
BTN_X, BTN_Y = 4.1, 3.1                      # button body
PWR_U, PWR_V = 5.2, 15.0                    # red power LED
BTN_H = 2.0                                 # plunger top above the board
# ---------------- 3.5 mm panel jack PJ-392 (maker's drawing, Yueqing Weinuoer, 2014: M6 x 0.5, 4.5 + 11.8 long, 8 mm round, 22.8 over the long lug)
JACK_D, JACK_TOTAL, THREAD_D, THREAD_L = 8.0, 16.3, 6.0, 4.5
JACK_METAL = 5.6                            # front part of the body is metal (= sleeve), the rest black nylon
LUG_LONG, LUG_SHORT, LUG_R, LUG_W, LUG_T = 6.5, 3.0, 2.5, 2.7, 0.3   # long lug = sleeve, points up; the two short ones left and right of the axis
NUT_OD, NUT_T = 8.0, 2.0                    # round knurled ring with two slots (diameter read off the maker's photo, thickness assumed)
# ---------------- plugs that must fit from outside
PLUG_W, PLUG_H = 12.5, 7.0                  # USB-C cable overmould
# ---------------- case
WALL, END, FLOOR, ROOF = 2.0, 1.8, 1.8, 1.8
CLR = 0.25                                  # board to case, each side
CHAMFER, SOFT = 2.0, 3.5                    # 45 degree lower edge (prints without support) and the radius that softens it
CHAMFER_T, SOFT_T = 1.3, 2.4                # the same for the upper edge; smaller, so the rim of the lid stays blunt
R_IN, R_OUT = 9.5, 6.0                      # plan corner radii at the 3DS end / at the output end
COLLAR_R, COLLAR = 4.4, 0.4                 # flat rings the jack nuts sit on
JACK_PITCH, HOLE_D, LUG_ROOM = 12.0, 6.3, 6.0   # LUG_ROOM = jack body to board; the long lug lies above the board edge
UNDER = 2.0                                 # room under the board for wires and joints
SCREW_X, SCREW_Y = 6.2, 7.4                 # 2 x M2 x 10 countersunk, from below
SCREW_L, HEAD_D, THRU_D, PILOT_D, POST_R, POST_Z, BOSS_R = 10.0, 4.0, 2.3, 1.6, 2.4, 5.4, 2.2
TAB_W, TAB_T, TAB_CUT, TAB_ROOT, TAB_TIP, NUB_GAP = 5.4, 1.0, 0.6, 8.5, 3.0, 0.3
EYE_H = 4.2                                 # lanyard eye, thickness
SKIN, WIN_D = 0.6, 2.6                      # thin spot over the LED
KEY_PLAY, KEY_W, KEY_X, KEY_Z = 0.4, 1.4, (0.5, 3.2), 8.0   # two lid ribs beside the long lug: the jack cannot turn and twist its wires off
RST_D, RST_SHIFT = 1.5, (0.3, -0.2)         # hole a little off the plunger centre, away from the LED ring;                               # pinhole over RST for a paper clip
FONT = "C:/Windows/Fonts/ARLRDBD.TTF"
TEXT, TEXT_H, TEXT_B = 0.4, 4.2, 0.3        # engraving depth and letter height on top, depth on the tab and the underside
LINE_IN, LINE_W, LINE_T = 2.5, 0.6, 0.3      # engraved line around the lid: distance from the edge, width, depth
# ---------------- derived
JZ = FLOOR + .4 + JACK_D / 2                # jack axis
SEAM = JZ + JACK_D / 2 + .4                 # body / lid parting plane = inner face of the roof
H = SEAM + ROOF
BODY_IN = JACK_TOTAL - THREAD_L             # jack body behind the wall
XB = END + BODY_IN + LUG_ROOM                 # board from XB to XB + PCB_W
L = XB + PCB_W + LUG_ROOM + BODY_IN + END
IW = PCB_L + 2 * CLR; W = IW + 2 * WALL
YB = -IW / 2 + CLR                          # USB edge of the board
ZB, ZT = FLOOR + UNDER, FLOOR + UNDER + PCB_T
XU = XB + PCB_W / 2                         # USB centre
ZU = ZT + USB_H / 2
RECESS_Y = YB - USB_OUT                     # recess floor = mouth of the socket
BOOT = (XB + BOOT_V, YB + BOOT_U); LED = (XB + LED_V, YB + LED_U); RST = (XB + RST_V, YB + RST_U); PWR = (XB + PWR_V, YB + PWR_U)
JACKS = [("3DS IN", 0, 0., -1), ("MIDI", L, JACK_PITCH / 2, 1), ("AUDIO", L, -JACK_PITCH / 2, 1)]


def box(x0, x1, y0, y1, z0, z1): return Pos((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2) * Box(x1 - x0, y1 - y0, z1 - z0)
def cyl(x, y, z0, z1, r, r2=None): return Pos(x, y, (z0 + z1) / 2) * (Cylinder(r, z1 - z0) if r2 is None else Cone(r, r2, z1 - z0))
def xcyl(x0, x1, y, z, r): return Pos((x0 + x1) / 2, y, z) * Rot(0, 90, 0) * Cylinder(r, x1 - x0)


def outline(d=0.):
    """plan of the case, moved inwards by d (ends by d + END - WALL)"""
    e = d + (END - WALL if d else 0)
    s = Pos(L / 2, 0) * Rectangle(L - 2 * e, W - 2 * d)
    v = s.vertices().sort_by(Axis.X)
    s = fillet(v[:2], R_IN - e)
    return fillet(s.vertices().sort_by(Axis.X)[-2:], R_OUT - e)


def shell():
    """outer form: rounded pill, 45 degree edges softened into the sides"""
    s = extrude(outline(), H)
    s = chamfer(s.faces().sort_by(Axis.Z)[0].edges(), CHAMFER); s = chamfer(s.faces().sort_by(Axis.Z)[-1].edges(), CHAMFER_T)
    for z, r in ((CHAMFER, SOFT), (H - CHAMFER_T, SOFT_T)): s = fillet([k for k in s.edges() if abs(k.center().Z - z) < 1e-3 and k.bounding_box().size.Z < 1e-3], r)
    return s


def collars():
    c = xcyl(-COLLAR, 3, 0, JZ, COLLAR_R)
    p = JACK_PITCH / 2
    c = c + xcyl(L - 3, L + COLLAR, p, JZ, COLLAR_R) + xcyl(L - 3, L + COLLAR, -p, JZ, COLLAR_R) + box(L - 3, L + COLLAR, -p, p, JZ - COLLAR_R, JZ + COLLAR_R)
    z = JZ - COLLAR_R + 1.2                                   # lower side bevelled at 45 degrees: no ledge in the air while printing
    for x, d in ((-COLLAR, -1), (L + COLLAR, 1)): c -= Pos(0, W, 0) * extrude(Plane.XZ * make_face(Polyline((x, z), (x - d * 4, z - 4), (x + d, z - 4), (x + d, z), close=True)), 2 * W)
    return c


def hook(g=0.):
    """45 degree hook of the lid at the output end; g = play"""
    x = L - END; y = 2.6 + g
    pts = [(x - 1.6 - g, SEAM + g), (x - 1.6 - g, 8.9 - g), (x + .8 + g, 8.9 - g), (x + .8 + g, 9.3 + 1.0 * g), (x - .2, 10.3 + 1.0 * g), (x - .2, SEAM + g)]
    return Pos(0, y, 0) * extrude(Plane.XZ * make_face(Polyline(*pts, close=True)), 2 * y)


def label(t, size): return Text(t, size, font_path=FONT) if os.path.exists(FONT) else Text(t, size, font="Arial", font_style=FontStyle.BOLD)
def text(t, x, y, size=TEXT_H, deep=TEXT): return Pos(x, y, H - deep) * extrude(label(t, size), 1)
def text_below(t, x, y, size): return Pos(x, y, TEXT_B) * Rot(180, 0, 0) * extrude(label(t, size), 1)


def make_body():
    s = shell()
    room = extrude(outline(WALL), H)                         # inside, with a 45 degree foot so the corner keeps its thickness
    room = Pos(0, 0, FLOOR) * room
    room = chamfer(room.faces().sort_by(Axis.Z)[0].edges(), 1.0)
    b = s - room + (collars() - box(END, L - END, -W, W, -1, H + 1) - box(-9, L + 9, -W, W, SEAM, H + 9))
    for x, y in ((SCREW_X, SCREW_Y), (SCREW_X, -SCREW_Y)): b += cyl(x, y, 1, POST_Z, POST_R)
    xl, xr, ya = XB - CLR, XB + PCB_W + CLR, YB + PCB_L
    for x0, x1, u0, u1 in ((xl - 1.6, xl, xl - 1.6, XB + 1.5), (xr, xr + 1.6, XB + PCB_W - 1.5, xr + 1.6)):      # corner seats at the antenna end
        b += box(u0, u1, ya - 2.0, IW / 2 + .5, 1, ZB) + box(x0, x1, ya - 1.1, IW / 2 + .5, 1, ZT + .8)
    b += box(XU - 2.5, XU + 2.5, -IW / 2 - .5, YB + 4.5, 1, ZB)                                                 # seat under the USB socket
    # lanyard eye in the free corner
    k = R_IN * (1 - 1 / sqrt(2)); ex, ey = k - 1.55, W / 2 - k + 1.55
    ring = cyl(ex, ey, 0, EYE_H, 3.6) + Pos(ex, ey, EYE_H / 2) * Rot(0, 0, -45) * Pos(2.3, 0, 0) * Box(4.6, 7.2, EYE_H)
    ring = chamfer(ring.faces().filter_by(Plane.XY).edges(), .6)
    b += ring - extrude(outline(WALL), H)
    b -= chamfer_hole(ex, ey, 1.55, EYE_H)
    # holes, and round pockets for the jack bodies
    for n, xe, y, d in JACKS: b -= xcyl(*sorted((xe - d * END, xe - d * (END + BODY_IN + .5))), y, JZ, JACK_D / 2 + .2)
    b -= xcyl(-3, END + .5, 0, JZ, HOLE_D / 2)
    for s_ in (1, -1): b -= xcyl(L - END - .5, L + 3, s_ * JACK_PITCH / 2, JZ, HOLE_D / 2)
    for s_ in (1, -1):
        b -= cyl(SCREW_X, s_ * SCREW_Y, -1, 9, THRU_D / 2) + cyl(SCREW_X, s_ * SCREW_Y, 0, HEAD_D / 2 - THRU_D / 2 + .25, HEAD_D / 2 + .25, THRU_D / 2)
    b -= usb_recess() + box(XU - USB_W / 2 - .2, XU + USB_W / 2 + .2, -W, YB + .01, ZT - .15, H + 1)
    b -= hook(.2)
    for x0 in (10.5, L - 17.5):                               # side grips
        for i in range(5):
            for s_ in (1, -1): b -= Pos(x0 + 1.8 * i, s_ * (W / 2 + .25), 6.2) * Rot(0, 0, 45) * Box(.92, .92, 6.4)
    b -= text_below("3DS-DJ", L / 2 + 3, 3.4, 6.5) + text_below("L MUSIC   R MIDI", L / 2 + 3, -4.4, 3.2)
    return finish(b & box(-20, L + 20, -40, 40, -1, SEAM), "dongle_body")


def chamfer_hole(x, y, r, h): return cyl(x, y, -1, h + 1, r) + cyl(x, y, 0, .5, r + .5, r) + cyl(x, y, h - .5, h, r, r + .5)


def usb_recess():
    r = box(XU - PLUG_W / 2 - .45, XU + PLUG_W / 2 + .45, -W, RECESS_Y, ZU - PLUG_H / 2 - .3, SEAM + 3)
    r = fillet(r.edges().filter_by(Axis.Y).sort_by(Axis.Z)[:2], 1.0)
    return r & box(-20, L + 20, -40, 40, -1, SEAM)


def make_lid():
    s = shell() & box(-20, L + 20, -40, 40, SEAM, H + 1)
    for s_ in (1, -1): s += cyl(SCREW_X, s_ * SCREW_Y, POST_Z + .1, SEAM + .5, BOSS_R)
    s += hook()
    # guide lips along the sides
    for x0, x1 in ((10.5, 17.0), (L - 17.5, L - 8)):
        for s_ in (1, -1):
            a, b = sorted((s_ * (IW / 2 - .15), s_ * (IW / 2 - 1.35))); s += box(x0, x1, a, b, SEAM - 1.2, SEAM + .5)
    # tongue closes the slot over the USB socket and holds it down
    s += box(XU - USB_W / 2 - .05, XU + USB_W / 2 + .05, RECESS_Y, YB + 1.9, ZT + USB_H + .15, SEAM + .5)
    # posts that hold the antenna end of the board down
    ya = YB + PCB_L
    for x0 in (XB + .1, XB + PCB_W - 1.7): s += box(x0, x0 + 1.6, ya - 1.7, IW / 2 - .15, ZT + .15, SEAM + .5)
    # light tube and thin spot over the LED
    s += cyl(*LED, ZT + 2.6, SEAM + .5, WIN_D / 2 + .8)
    s -= cyl(*LED, 0, H - SKIN, WIN_D / 2)
    s -= cyl(*LED, H - .3, H + 1, WIN_D / 2 + .8) - cyl(*LED, 0, H + 2, WIN_D / 2 + .25)
    s -= cyl(RST[0] + RST_SHIFT[0], RST[1] + RST_SHIFT[1], 0, H + 1, RST_D / 2)
    # ribs beside the long lug of each jack
    for n, xe, y, d in JACKS:
        x0, x1 = sorted(xe - d * (END + BODY_IN + k) for k in KEY_X)
        for a in (1, -1): s += box(x0, x1, *sorted((y + a * (LUG_W / 2 + KEY_PLAY), y + a * (LUG_W / 2 + KEY_PLAY + KEY_W))), KEY_Z, SEAM + .5)
    # push tab over BOOT: U-shaped cut, thinned from inside
    x, y = BOOT; x0, x1, y0 = x - TAB_W / 2, x + TAB_W / 2, y - TAB_TIP
    s -= box(x0 - TAB_CUT, x1 + TAB_CUT, y0 - TAB_CUT, TAB_ROOT, SEAM - .01, H - TAB_T)
    u = fillet(box(x0 - TAB_CUT, x1 + TAB_CUT, y0 - TAB_CUT, TAB_ROOT, 0, H + 1).edges().filter_by(Axis.Z).sort_by(Axis.Y)[:2], 2.0 + TAB_CUT)
    s -= u - fillet(box(x0, x1, y0, TAB_ROOT + 1, -1, H + 2).edges().filter_by(Axis.Z).sort_by(Axis.Y)[:2], 2.0)
    s += cyl(x, y, ZT + BTN_H + NUB_GAP, H - TAB_T + .1, 1.2, 1.5)
    s -= cyl(x, y, H - .3, H + 1, 1.5)
    for s_ in (1, -1): s -= cyl(SCREW_X, s_ * SCREW_Y, 0, SCREW_L + .9, PILOT_D / 2)
    # labels
    s -= text("3DS IN", 11.4, 0) + text("MIDI", L - 10.9, JACK_PITCH / 2 - .4) + text("AUDIO", L - 10.9, -JACK_PITCH / 2 + .4) + text("USB", XU, -8.35, 3.4) + text("BT", BOOT[0], 3.6, 3.2, TEXT_B)
    s -= Pos(0, 0, H - LINE_T) * (extrude(outline(LINE_IN), 1) - extrude(outline(LINE_IN + LINE_W), 1))
    return finish(s, "dongle_lid")


def finish(p, name):
    so = p.solids()
    if len(so) != 1: print("WARNING", name, "has", len(so), "solids", [round(x.volume, 2) for x in so])
    r = max(so, key=lambda k: k.volume); r.label = name; return r


# ---------------- simple models of what goes inside
def lab(s, n, c): s = s if not hasattr(s, "solids") or len(s.solids()) != 1 else s.solids()[0]; s.label = n; s.color = Color(c); s.hexc = c; return s


def jack(x_end, y, d):
    """d = -1: the plug comes from -x.  Returns metal front, nylon rear, lugs, nut"""
    f = lambda a, b: sorted((x_end - d * a, x_end - d * b))      # a, b measured inwards from the outer wall face
    e, m = END + BODY_IN, END + JACK_METAL
    bore = xcyl(*f(-9, 12), y, JZ, 1.8)
    front = xcyl(*f(END, m), y, JZ, JACK_D / 2) + xcyl(*f(END - THREAD_L, END), y, JZ, THREAD_D / 2) - bore
    rear = xcyl(*f(m, e), y, JZ, JACK_D / 2) - bore
    z = JZ + LUG_R; lugs = box(*f(e, e + LUG_LONG), y - LUG_W / 2, y + LUG_W / 2, z - LUG_T / 2, z + LUG_T / 2) - cyl(x_end - d * (e + LUG_LONG - 1.4), y, 0, H, .6)
    for a in (1, -1): lugs += box(*f(e, e + LUG_SHORT), y + a * LUG_R - LUG_T / 2, y + a * LUG_R + LUG_T / 2, JZ - 1.3, JZ + 1.3)
    n0, n1 = f(-COLLAR - NUT_T, -COLLAR); pts = [((NUT_OD / 2 - .25 * (k % 2)) * cos(radians(k * 5)), (NUT_OD / 2 - .25 * (k % 2)) * sin(radians(k * 5))) for k in range(72)]
    nut = Pos((n0 + n1) / 2, y, JZ) * Rot(0, 90, 0) * extrude(make_face(Polyline(*pts, close=True)), NUT_T / 2, both=True) - xcyl(n0 - 1, n1 + 1, y, JZ, THREAD_D / 2)
    x = x_end + d * (COLLAR + NUT_T); nut -= box(x - .6, x + .6, y - 9, y + 9, JZ - .5, JZ + .5)
    return front, rear, lugs, nut


def make_parts():
    out = []
    for n, xe, y, d in JACKS:
        for q, k, c in zip(jack(xe, y, d), ("jack PJ-392 front ", "jack PJ-392 rear ", "jack PJ-392 lugs ", "nut "), ("#c9ccd1", "#30343a", "#e3d9b8", "#dfe2e6")): out.append(lab(q, k + n, c))
    pcb = box(XB, XB + PCB_W, YB, YB + PCB_L, ZB, ZT)
    for i in range(8):
        for v in (PIN_EDGE, PCB_W - PIN_EDGE): pcb -= cyl(XB + v, YB + PIN_FIRST + i * PIN_PITCH, 0, 9, .5)
    out.append(lab(pcb, "SuperMini board", "#22252a"))
    u = box(XU - USB_W / 2, XU + USB_W / 2, RECESS_Y, RECESS_Y + USB_LEN, ZT, ZT + USB_H); u = fillet(u.edges().filter_by(Axis.Y), 1.4)
    out.append(lab(u - fillet(box(XU - 4.17, XU + 4.17, RECESS_Y - 1, RECESS_Y + 6, ZU - 1.28, ZU + 1.28).edges().filter_by(Axis.Y), 1.2), "USB-C socket", "#c9ccd1"))
    for n, (x, y) in (("BOOT", BOOT), ("RST", RST)): out.append(lab(box(x - BTN_X / 2, x + BTN_X / 2, y - BTN_Y / 2, y + BTN_Y / 2, ZT, ZT + 1.4) + cyl(x, y, ZT + 1, ZT + BTN_H, .7), "button " + n, "#d8dade"))
    out.append(lab(box(LED[0] - .8, LED[0] + .8, LED[1] - .4, LED[1] + .4, ZT, ZT + .6), "LED GPIO8", "#3b82f6"))
    out.append(lab(box(PWR[0] - .4, PWR[0] + .4, PWR[1] - .8, PWR[1] + .8, ZT, ZT + .6), "LED power", "#d84a3a"))
    out.append(lab(box(XU - 2.8, XU + 2.8, YB + 12, YB + 17.6, ZT, ZT + .9), "ESP32-C3", "#111418"))
    out.append(lab(box(XU - 3.5, XU + 3.5, YB + PCB_L - 2.3, YB + PCB_L - .3, ZT, ZT + 1), "antenna", "#b4372f"))
    for i in range(8):                                        # solder joints with cut wire ends
        for v in (PIN_EDGE, PCB_W - PIN_EDGE): out.append(lab(cyl(XB + v, YB + PIN_FIRST + i * PIN_PITCH, ZB - 1.0, ZT + 1.0, .85) - box(0, L, -30, 30, ZB, ZT), "joint", "#b8bcc2"))
    for k, (x, y, z) in enumerate(RES): out.append(lab(xcyl(x - 3.15, x + 3.15, y, z, 1.2) + xcyl(x - 4.4, x + 4.4, y, z, .3), f"resistor {k + 1}", "#d9b98a"))
    out.append(lab(fillet(box(*CAP).edges().filter_by(Axis.Y), 1.2), "capacitor 100 nF", "#c98a2b"))
    for s_ in (1, -1):
        out.append(lab(cyl(SCREW_X, s_ * SCREW_Y, .15, 1.15, 1.9, 1.0) + cyl(SCREW_X, s_ * SCREW_Y, 1.1, .15 + SCREW_L, 1.0), "screw M2 x 10", "#aeb3ba"))
    return out


# 1 k, 2 x 10 k, 10 ohm, 2 x 68 ohm (side by side = 33 ohm 0.5 W), all 0.25 W: body 6.3 x 2.4; ceramic 100 nF
RES = [(13.3, 6.1, 3.7), (13.3, 9.0, 3.7), (13.3, 9.6, 6.9), (13.3, -6.1, 3.7), (13.3, -9.0, 3.7), (13.3, -9.6, 6.9)]
HALF_W = 9.4                                 # y of the 1/2 W alternative
CAP = (10.8, 15.8, -7.9, -4.7, 5.2, 10.0)


def wire_space():
    """space kept free for wires: under the board and past the jack bodies"""
    return [lab(box(XB + 2.6, XB + PCB_W - 2.6, YB + 6.2, YB + PCB_L - 2.4, FLOOR + .1, ZB - .1), "wire space under the board", "#8fd3a8"),
            lab(box(XB + PCB_W + .3, XB + PCB_W + LUG_ROOM - .3, -9, 9, FLOOR + .1, JZ - 1.5), "wire space under the output lugs", "#8fd3a8"),
            lab(box(XB + PCB_W + .3, XB + PCB_W + LUG_ROOM - .3, -2.7, 2.7, JZ - 1.4, SEAM - .2), "wire space between the output lugs", "#8fd3a8"),
            lab(box(END + BODY_IN + LUG_SHORT + .3, XB - .3, -9, 9, JZ - 1, JZ + 1.8), "wire space input lugs to board", "#8fd3a8")]


# ---------------- checks (every number is measured on the finished solids)
def common(a, b):
    p, q = a.bounding_box(), b.bounding_box()                 # quick way out: boxes apart
    if any(getattr(p.min, k) > getattr(q.max, k) or getattr(q.min, k) > getattr(p.max, k) for k in "XYZ"): return 0.
    c = a & b
    if c is None: return 0.
    return c.volume if hasattr(c, "volume") else sum(k.volume for k in c)


def mesh(s, tol=.02, ang=.1):
    import trimesh
    v, f = s.tessellate(tol, ang)
    m = trimesh.Trimesh([(p.X, p.Y, p.Z) for p in v], f, process=True); m.merge_vertices(digits_vertex=5); return m


def rays(m, o, d):
    """first hit distance along d (unit) for every origin; plain numpy, small batches"""
    T = m.triangles; a, e1, e2 = T[:, 0], T[:, 1] - T[:, 0], T[:, 2] - T[:, 0]; out = np.full(len(o), np.inf); hit = np.zeros(len(o), int)
    for i in range(0, len(o), 64):
        O, D = o[i:i + 64, None], d[i:i + 64, None]; h = np.cross(D, e2[None]); q = (h * e1).sum(-1)
        with np.errstate(all="ignore"):
            q = np.where(np.abs(q) < 1e-9, np.nan, q); f = 1 / q; s = O - a; u = f * (s * h).sum(-1); k = np.cross(s, e1[None]); v = f * (D * k).sum(-1); t = f * (k * e2).sum(-1)
        t[np.isnan(t) | (u < 0) | (v < 0) | (u + v > 1) | (t < 1e-3)] = np.inf; out[i:i + 64] = t.min(1); hit[i:i + 64] = t.argmin(1)
    return out, hit


def check(body, lid, parts, wires, part):
    import trimesh
    bad = 0
    def ok(c, *t):
        nonlocal bad; bad += not c; print("ok  " if c else "FAIL", *t, flush=True)
    if part > 1: return (check2 if part == 2 else check3)(body, lid, parts, ok, lambda: done(bad))
    print("-- solids")
    for s in (body, lid):
        m = trimesh.load(f"{HERE}/{s.label}.stl"); st = import_step(f"{HERE}/{s.label}.step"); b = st.bounding_box()
        d = np.abs(m.bounds - np.array([tuple(b.min), tuple(b.max)])).max()
        ok(s.is_valid and len(s.solids()) == 1 and m.is_watertight and m.body_count == 1 and d < .03 and abs(m.volume / st.volume - 1) < .003,
           f"{s.label}: valid {s.is_valid}, solids {len(s.solids())}, watertight {m.is_watertight}, {s.volume / 1000:.2f} cm3, size {b.size.X:.2f} x {b.size.Y:.2f} x {b.size.Z:.2f}, STL-STEP bounds differ {d:.4f}, volume ratio {m.volume / st.volume:.5f}")
    print("-- interference (mm3) and smallest gaps")
    v = common(body, lid); ok(v < 1e-3, f"body x lid {v:.4f}, gap {body.distance_to(lid):.3f} (they touch at the seam)")
    for p in parts + wires:
        a, b = common(p, body), common(p, lid); screw = p.label.startswith("screw")
        if p.label == "joint" and a + b < 1e-3: continue
        ok(a < 1e-3 and (b < 1e-3 or screw), f"{p.label}: body {a:.3f} gap {body.distance_to(p):.2f}; lid {b:.3f} gap {lid.distance_to(p):.2f}" + (" (thread bite)" if screw else ""))
    j = [p for p in parts if p.label == "joint"]; print(f"     joints: smallest gap to body {min(body.distance_to(p) for p in j):.2f}, to lid {min(lid.distance_to(p) for p in j):.2f}")
    hw = xcyl(8.9, 17.9, -HALF_W, 3.8, 1.6); v = common(hw, body) + common(hw, lid) + sum(common(hw, p) for p in parts if not p.label.startswith(("resistor 4", "resistor 5", "capacitor"))); ok(v < 1e-3, f"one 1/2 W resistor 9 x 3.2 instead of the two 68 ohm: cut {v:.3f} mm3, gap to body {body.distance_to(hw):.2f}, to the jack {min(p.distance_to(hw) for p in parts if p.label.startswith('jack')):.2f}, to the lid {lid.distance_to(hw):.2f}")
    n = 0
    for i, p in enumerate(parts):
        for q in parts[i + 1:]:
            if "joint" in (p.label, q.label) and not (p.label + q.label).count("lugs"): continue
            v = common(p, q)
            if v > 1e-3: n += 1; print("     parts overlap:", p.label, "/", q.label, round(v, 3))
    ok(n == 0, "parts among themselves:", n, "overlaps")
    print("-- plugs from outside")
    pl = box(XU - PLUG_W / 2, XU + PLUG_W / 2, -40, RECESS_Y - .05, ZU - PLUG_H / 2, ZU + PLUG_H / 2)
    ok(common(pl, body) + common(pl, lid) < 1e-3, f"USB overmould {PLUG_W} x {PLUG_H}: side play 0.45, upper/lower play 0.30, socket mouth {abs(RECESS_Y - (-W / 2)):.2f} below the outside, level with the recess floor")
    r = JACK_PITCH / 2 - .25; pg = [xcyl(L + COLLAR + NUT_T + .1, L + 30, s * JACK_PITCH / 2, JZ, r) for s in (1, -1)]
    print(f"     two 3.5 mm plugs side by side: up to {2 * r:.1f} mm diameter each; gap between the nuts {JACK_PITCH - NUT_OD:.2f}; thread stands {THREAD_L - END - COLLAR - NUT_T:.2f} mm out of the nut")
    for n, xe, y, d in JACKS:                                 # turning the jack about its axis must be stopped by the lid
        lg = [p for p in parts if p.label == "jack PJ-392 lugs " + n][0]; k = next((k for k in range(1, 40) if common(Pos(0, y, JZ) * Rot(k, 0, 0) * Pos(0, -y, -JZ) * lg, lid) > 1e-3), 99); ok(k <= 15, f"jack {n}: lid ribs stop it after about {k} degrees of turning")
    ln = min(body.distance_to(xcyl(-30, -COLLAR - .1, 0, JZ, 6)), 99); print(f"     12 mm plug at 3DS IN to lanyard eye: {ln:.2f}")
    return done(bad)


def done(bad): print("RESULT", "all checks passed" if not bad else f"{bad} FAILED"); return bad


def check2(body, lid, parts, ok, end):
    import trimesh
    print("-- walls (ray thickness from outside where both faces are about parallel, 6000 points a part)")
    for s in (body, lid):
        m = mesh(s); np.random.seed(1); q, fi = trimesh.sample.sample_surface(m, 6000, seed=1); nn = m.face_normals[fi]; (t, hit) = rays(m, q - nn * 1e-3, -nn)
        out = (np.abs(q[:, 1]) > IW / 2) | (q[:, 0] < END - .1) | (q[:, 0] > L - END + .1) | (q[:, 2] < .01) | (q[:, 2] > H - .5); out &= (m.face_normals[hit] * nn).sum(1) < -.8; out &= ~((q[:, 2] > H - .45) & (q[:, 2] < H - 1e-5) & (np.abs(q[:, 1]) < 11.3)); t2, q2 = t[out], q[out]
        o = np.argsort(t2); print(f"     {s.label}: 1 % {np.percentile(t2, 1):.2f}, 5 % {np.percentile(t2, 5):.2f}, median {np.median(t2):.2f}; thinnest:", "; ".join(f"{t2[k]:.2f} at ({q2[k][0]:.1f},{q2[k][1]:.1f},{q2[k][2]:.1f})" for k in o[:400:50]))
    print(f"     nominal: side {WALL}, ends {END} + collar {COLLAR} = {END + COLLAR} (nut has {THREAD_L - END - COLLAR:.1f} of thread), floor {FLOOR}, roof {ROOF}, under text {ROOF - TEXT:.1f}, USB web {RECESS_Y * -1 - IW / 2:.2f}, LED skin {SKIN}, tab {TAB_T}")
    for s, up in ((body, 1), (lid, -1)):                      # print direction: body upwards, lid on its outer face
        m = mesh(s); nz = m.face_normals[:, 2] * up; zc = m.triangles_center[:, 2]; bed = (zc < .01) if up > 0 else (zc > H - .01); o = (nz < -.72) & ~bed; c = m.triangles_center[o]; ar = m.area_faces[o]
        groups = {}
        for (x, y, z), g_ in zip(c, ar): kk = (int(round(x / 6) * 6), int(round(y / 6) * 6), float(round(z, 1))); groups[kk] = groups.get(kk, 0) + g_
        print(f"     {s.label}: {ar.sum():.1f} mm2 steeper than 45 degrees off the bed;", "; ".join(f"{a:.1f} near {k_}" for k_, a in sorted(groups.items(), key=lambda t: -t[1])[:8]))
    k = R_IN * (1 - 1 / sqrt(2)); e = box(-9, 9, -.02, .02, -1, 9); cut = Pos(k - .1, W / 2 - k + .1, 0) * Rot(0, 0, 45) * e & body      # section where the eye meets the wall
    print(f"     lanyard eye: joined to the wall over {cut.volume / .04:.1f} mm2 (section just outside the corner), ring wall {3.6 - 1.55:.2f} x {EYE_H}")
    print("-- screws, hook, tab")
    tip = .15 + SCREW_L
    ok(tip - POST_Z > 3.5 and H - (SCREW_L + .9) >= 1.2, f"2 x M2 x {SCREW_L:.0f} countersunk: {tip - POST_Z - .1:.2f} mm in the lid boss, pilot {PILOT_D}, boss wall {BOSS_R - PILOT_D / 2:.2f}, {SCREW_L + .9 - tip:.2f} free below the tip, {H - SCREW_L - .9:.2f} roof left")
    for z in (.2, .4, .6): 
        if common(copy.copy(lid).moved(Location((0, 0, z))), body) > 1e-3: break
    lift = z; vb = common(Pos(0, 0, .8) * lid & box(L - 8, L + 2, -5, 5, 0, H), body); ok(vb > .3, f"hook: catches after {lift:.1f} mm of lift, overlap at 0.8 mm lift {vb:.2f} mm3, reach {.8 + .2:.1f} mm x 5.2 mm wide, pocket leaves {COLLAR + END - 1.0:.2f} mm wall")
    ln = TAB_ROOT - BOOT[1]; dl = NUB_GAP + .25; I = TAB_W * TAB_T ** 3 / 12
    ok(1.5 * TAB_T * dl / ln ** 2 < .01, f"BOOT tab: length to nub {ln:.2f}, press {dl:.2f} mm -> strain {150 * TAB_T * dl / ln ** 2:.2f} %, force {3 * 2200 * I * dl / ln ** 3:.2f} N at E 2.2 GPa plus the button; nub to plunger {lid.distance_to([p for p in parts if p.label == 'button BOOT'][0]):.2f}")
    pin = cyl(RST[0] + RST_SHIFT[0], RST[1] + RST_SHIFT[1], ZT + BTN_H + .05, H + 20, .5); print(f"     1 mm pin through the RST hole: gap {lid.distance_to(pin):.2f} (cut {common(pin, lid):.3f} mm3)")
    return end()


def check3(body, lid, parts, ok, end):
    print("-- assembly order")
    g = lambda n: [p for p in parts if n in p.label]
    for n, xe, y, d in JACKS:                                 # jack goes down 6 mm behind its hole, then forward
        jk = Compound(children=[copy.copy(p) for p in parts if p.label.startswith("jack") and p.label.endswith(n)]); b = -d * 5.2
        worst = max(common(Pos(b, 0, z) * jk, body) for z in (14, 9, 5, 2.5, 1, 0)); w2 = max(common(Pos(b * k, 0, 0) * jk, body) for k in (.75, .5, .25, .1))
        ok(worst + w2 < 1e-3, f"jack {n}: down behind the hole, then 5.2 mm outwards, body cut {worst + w2:.4f} mm3")
    bd = g("board") + g("USB") + g("button") + g("joint"); w = max(common(Pos(0, 0, z) * p, body) for p in bd for z in (8, 4, 2, 1, .5, .2)); jk = [p for p in parts if p.label.startswith("jack")]
    w3 = max(common(Pos(0, 0, z) * p, q) for p in bd for q in jk if "lugs" not in q.label for z in (8, 4, 2, 1)); ok(w + w3 < 1e-3, f"board with socket and joints straight down: body {w:.4f}, jacks {w3:.4f} mm3")
    px, pz = L, SEAM; worst = 0; st = [p for p in parts if not p.label.startswith(("screw", "nut", "joint"))]
    for a in (.3, .6, 1, 2, 3, 5, 8, 12):
        k = Pos(px, 0, pz) * Rot(0, a, 0) * Pos(-px, 0, -pz) * lid; c = common(k, body), max(common(k, p) for p in st); worst = max(worst, *c)
        if max(c) > 1e-3: print(f"     lid at {a} deg: body {c[0]:.3f}, parts {c[1]:.3f} mm3")
    ok(worst < .15, f"lid swings down around its output edge, hook first: largest cut {worst:.3f} mm3")
    return end()


# ---------------- pictures: z-buffer in numpy, ink lines where depth or direction jump
def paint(items, cam, name, width=1500, notes=(), light=(-.45, -.35, .85), bg=(.955, .945, .92), SS=2):
    from PIL import Image, ImageDraw, ImageFont
    f = np.array(cam, float); f /= np.linalg.norm(f); r = np.cross([0, 0, 1], f); r /= np.linalg.norm(r); u = np.cross(f, r); Q = np.array([r, u, f]).T; li = np.array(light) / np.linalg.norm(light)
    allv = np.vstack([m.vertices @ Q for m, _ in items]); lo, hi = allv.min(0) - 5, allv.max(0) + 5; s = width * SS / (hi[0] - lo[0]); w, h = width * SS, int((hi[1] - lo[1]) * s)
    Z = np.full((h, w), -1e9); N = np.zeros((h, w, 3)); C = np.ones((h, w, 3)) * bg; ID = np.zeros((h, w), int)
    for k, (m, col) in enumerate(items):
        P = m.triangles @ Q; nr = m.face_normals; col = np.array([int(col[i:i + 2], 16) for i in (1, 3, 5)]) / 255
        X, Y = (P[..., 0] - lo[0]) * s, (hi[1] - P[..., 1]) * s
        for i in np.where(nr @ f > 1e-3)[0]:
            x, y, z = X[i], Y[i], P[i, :, 2]; x0, x1, y0, y1 = max(int(x.min()), 0), min(int(x.max()) + 2, w), max(int(y.min()), 0), min(int(y.max()) + 2, h)
            den = (y[1] - y[2]) * (x[0] - x[2]) + (x[2] - x[1]) * (y[0] - y[2])
            if abs(den) < 1e-9: continue
            gx, gy = np.arange(x0, x1)[None], np.arange(y0, y1)[:, None]
            a = ((y[1] - y[2]) * (gx - x[2]) + (x[2] - x[1]) * (gy - y[2])) / den; b = ((y[2] - y[0]) * (gx - x[2]) + (x[0] - x[2]) * (gy - y[2])) / den; c = 1 - a - b
            zz = a * z[0] + b * z[1] + c * z[2]; M = (a >= -1e-6) & (b >= -1e-6) & (c >= -1e-6) & (zz > Z[y0:y1, x0:x1])
            if M.any():
                Z[y0:y1, x0:x1][M] = zz[M]; N[y0:y1, x0:x1][M] = nr[i]; ID[y0:y1, x0:x1][M] = k + 1; C[y0:y1, x0:x1][M] = np.clip(col * (.5 + .55 * max(nr[i] @ li, 0) + .06 * nr[i][2]), 0, 1)
    ink = np.zeros((h, w), bool)
    for ax in (0, 1):
        a, b = [slice(None)] * 2, [slice(None)] * 2; a[ax], b[ax] = slice(1, None), slice(None, -1); a, b = tuple(a), tuple(b)
        ink[a] |= (np.abs(Z[a] - Z[b]) > .5) | ((N[a] * N[b]).sum(-1) < .86) & (ID[a] > 0) | (ID[a] != ID[b])
    ink[1:] |= ink[:-1]; ink[:, 1:] |= ink[:, :-1]; C[ink] = C[ink] * .22
    im = Image.fromarray((C * 255).astype(np.uint8)).resize((w // SS, h // SS), Image.LANCZOS); d = ImageDraw.Draw(im); ft = ImageFont.truetype("arial.ttf", 21)
    for t, p, (dx, dy) in notes:
        q = np.array(p) @ Q; x, y = (q[0] - lo[0]) * s / SS, (hi[1] - q[1]) * s / SS; d.line((x, y, x + dx, y + dy), fill=(60, 55, 70), width=2); d.ellipse((x - 3, y - 3, x + 3, y + 3), fill=(60, 55, 70))
        b = d.textbbox((0, 0), t, font=ft); d.text((x + dx + (6 if dx > 0 else -6 - b[2] if dx < 0 else -b[2] / 2), y + dy - (12 if dx else 26 if dy < 0 else -4)), t, fill=(45, 40, 55), font=ft)
    im.save(f"{HERE}/{name}.png"); print("picture", name, im.size)


def trimesh_disc(x, y, z, r):
    import trimesh
    return trimesh.creation.cylinder(r, .02, 48).apply_translation((x, y, z))


def draw(body, lid, parts):
    M = lambda s: mesh(s, .006, .07); c1, c2 = "#7d6bb5", "#e4def2"
    mb, ml = M(body), M(lid)
    def split(m, zs, c, c2):                                  # engraved floors in a darker tone
        z = m.triangles[:, :, 2]; e = np.any([np.abs(z - k).max(1) < 1e-3 for k in zs], 0); return [(m.submesh([~e], append=True), c), (m.submesh([e], append=True), c2)]
    B, D = split(mb, (TEXT_B,), c1, "#4b3d7d"), split(ml, (H - TEXT, H - TEXT_B), c2, "#6f5fa8")
    glow = trimesh_disc(*LED, H + .01, WIN_D / 2 + .2); D.append((glow, "#8fc4ff")); pm = [(mesh(p, .01, .1), p) for p in parts]
    out = B + D + [(m, p.hexc) for m, p in pm if p.label.startswith(("nut", "USB", "jack", "screw"))]
    below = np.array([[1, 0, 0, 0], [0, -1, 0, 0], [0, 0, -1, H], [0, 0, 0, 1.]])
    T = lambda m, k: (lambda c: (c.apply_transform(k), c)[1])(m.copy())
    turn = np.array([[-1, 0, 0, L + 26], [0, -1, 0, 37], [0, 0, 1, 0], [0, 0, 0, 1.]])                         # second copy, turned round, shows the 3DS end
    paint(out + [(T(m, turn), c) for m, c in out], (.42, -.78, .80), "dongle_closed", 1700)
    paint([(T(m, below), c) for m, c in out], (.10, -.45, 1.0), "dongle_underside", 1300)
    flip = np.array([[1, 0, 0, 0], [0, -1, 0, 36], [0, 0, -1, H], [0, 0, 0, 1.]]); ins = []                   # lid turned over, behind the body
    for m, p in pm:
        dx = (-7 if "3DS" in p.label else 7) if p.label.startswith("nut") else 0; m = m.copy()
        m.apply_translation((dx, 0, -13 if p.label.startswith("screw") else 0)); ins.append((m, p.hexc))
    paint([(mb, c1), (T(ml, flip), c2)] + ins, (.22, -.62, 1.0), "dongle_open", 1700)


if __name__ == "__main__":
    print(f"case {L:.2f} x {W:.2f} x {H:.2f}  seam z {SEAM:.2f}  jack z {JZ:.2f}  board z {ZB:.2f}..{ZT:.2f}  BOOT {BOOT}  LED {LED}")
    body, lid = make_body(), make_lid(); parts = make_parts(); wires = wire_space()
    body.color, lid.color = Color("#5b4b8a"), Color("#cfc8e8")
    todo = [a for a in sys.argv if a in ("--check1", "--check2", "--check3", "--draw")]
    if not todo:
        flip = Pos(0, 0, H) * Rot(180, 0, 0)
        lid_p = flip * copy.copy(lid); lid_p.label = "dongle_lid"
        export_step(body, f"{HERE}/dongle_body.step"); export_step(lid_p, f"{HERE}/dongle_lid.step")
        for p, n in ((body, "body"), (lid_p, "lid")): export_stl(p, f"{HERE}/dongle_{n}.stl", tolerance=.02, angular_tolerance=.15)
        export_step(Compound(label="dongle_assembly", children=[copy.copy(p) for p in [body, lid] + parts + wires]), f"{HERE}/dongle_assembly.step")
    for n in (1, 2, 3):
        if f"--check{n}" in todo: check(body, lid, parts, wires, n)
    if "--draw" in todo: draw(body, lid, parts)
