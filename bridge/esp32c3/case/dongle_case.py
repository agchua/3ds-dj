"""In-line 3DS -> MIDI dongle case for an ESP32-C3 SuperMini.  All sizes in mm.
  python dongle_case.py            build: STEP + STL of body and lid, assembly STEP, then all checks
  python dongle_case.py --draw     also draw the two pictures (small numpy painter, one process, no GPU)
Frame: x = 0 is the 3DS end, x = L the output end, USB-C looks to -y, z = 0 is the underside.
Assembly order: wires on the jacks -> jacks in from above, nuts on -> board down into its slot -> lid hook in, lid down -> two screws from below."""
import copy, os, sys
from math import cos, radians, sin, sqrt
import numpy as np
from build123d import *

HERE = os.path.dirname(os.path.abspath(__file__))
# ---------------- ESP32-C3 SuperMini (published: 22.52 x 18.00; the rest read from the maker's pin drawing and a photo; clones vary: MEASURE YOURS)
PCB_L, PCB_W, PCB_T = 22.52, 18.0, 1.2      # L runs along y here, USB edge at -y
USB_W, USB_H, USB_LEN, USB_OUT = 8.94, 3.2, 7.35, 1.3   # USB-C shell, USB_OUT = overhang past the board edge
PIN_FIRST, PIN_PITCH, PIN_EDGE = 1.55, 2.54, 1.38       # first pad from the USB edge, pitch, pad centre from the long edge
BOOT_U, BOOT_V = 8.8, 12.0                  # BOOT plunger from the USB edge / from the board edge with 5V, G, 3.3, 4, 3, 2, 1, 0
RST_U, RST_V = 8.8, 6.6
LED_U, LED_V = 11.2, 4.5                    # blue LED on GPIO8
BTN_H = 2.0                                 # plunger top above the board
# ---------------- 3.5 mm panel jack PJ-392 (published: body 8 x 8 x 16...16.2 over all without lugs; thread and lugs: MEASURE YOURS)
JACK_D, JACK_TOTAL, THREAD_D, THREAD_L, LUG_L = 8.0, 16.2, 6.0, 4.5, 4.8
NUT_AF, NUT_T = 8.0, 2.0
# ---------------- plugs that must fit from outside
PLUG_W, PLUG_H = 12.5, 7.0                  # USB-C cable overmould
# ---------------- case
WALL, END, FLOOR, ROOF = 2.0, 1.8, 1.8, 1.8
CLR = 0.25                                  # board to case, each side
CHAMFER, SOFT = 2.0, 3.5                    # 45 degree edge (prints without support) and the radius that softens it
R_IN, R_OUT = 8.0, 5.0                      # plan corner radii at the 3DS end / at the output end
COLLAR_R, COLLAR = 4.4, 0.4                 # flat rings the jack nuts sit on
JACK_PITCH, HOLE_D, LUG_GAP = 12.0, 6.3, 1.2
UNDER = 2.0                                 # room under the board for wires and joints
SCREW_X, SCREW_Y = 5.6, 7.9                 # 2 x M2 x 10 countersunk, from below
SCREW_L, HEAD_D, THRU_D, PILOT_D, POST_R, POST_Z, BOSS_R = 10.0, 4.0, 2.3, 1.6, 2.4, 5.4, 2.2
TAB_W, TAB_T, TAB_CUT, TAB_ROOT, TAB_TIP, NUB_GAP = 5.4, 1.0, 0.6, 8.5, 3.0, 0.3
SKIN, WIN_D = 0.6, 3.2                      # thin spot over the LED
TEXT, TEXT_H = 0.4, 3.9
# ---------------- derived
JZ = FLOOR + .4 + JACK_D / 2                # jack axis
SEAM = JZ + JACK_D / 2 + .4                 # body / lid parting plane = inner face of the roof
H = SEAM + ROOF
BODY_IN = JACK_TOTAL - THREAD_L             # jack body behind the wall
XB = END + BODY_IN + LUG_L + LUG_GAP        # board from XB to XB + PCB_W
L = XB + PCB_W + LUG_GAP + LUG_L + BODY_IN + END
IW = PCB_L + 2 * CLR; W = IW + 2 * WALL
YB = -IW / 2 + CLR                          # USB edge of the board
ZB, ZT = FLOOR + UNDER, FLOOR + UNDER + PCB_T
XU = XB + PCB_W / 2                         # USB centre
ZU = ZT + USB_H / 2
RECESS_Y = YB - USB_OUT                     # recess floor = mouth of the socket
BOOT = (XB + BOOT_V, YB + BOOT_U); LED = (XB + LED_V, YB + LED_U); RST = (XB + RST_V, YB + RST_U)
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
    s = chamfer(s.faces().sort_by(Axis.Z)[0].edges() + s.faces().sort_by(Axis.Z)[-1].edges(), CHAMFER)
    e = [k for k in s.edges() if abs(k.center().Z - CHAMFER) < 1e-3 or abs(k.center().Z - (H - CHAMFER)) < 1e-3]
    return fillet([k for k in e if abs(k.bounding_box().size.Z) < 1e-3], SOFT)


def collars():
    c = xcyl(-COLLAR, 3, 0, JZ, COLLAR_R)
    p = JACK_PITCH / 2
    return c + xcyl(L - 3, L + COLLAR, p, JZ, COLLAR_R) + xcyl(L - 3, L + COLLAR, -p, JZ, COLLAR_R) + box(L - 3, L + COLLAR, -p, p, JZ - COLLAR_R, JZ + COLLAR_R)


def hook(g=0.):
    """45 degree hook of the lid at the output end; g = play"""
    x = L - END; y = 2.6 + g
    pts = [(x - 1.6 - g, SEAM + g), (x - 1.6 - g, 8.9 - g), (x + .8 + g, 8.9 - g), (x + .8 + g, 9.3 + 1.0 * g), (x - .2, 10.3 + 1.0 * g), (x - .2, SEAM + g)]
    return Pos(0, y, 0) * extrude(Plane.XZ * make_face(Polyline(*pts, close=True)), 2 * y)


def text(t, x, y, size=TEXT_H): return Pos(x, y, H - TEXT) * extrude(Text(t, size, font="Arial", font_style=FontStyle.BOLD), 1)


def make_body():
    s = shell()
    room = extrude(outline(WALL), H)                         # inside, with a 45 degree foot so the corner keeps its thickness
    room = Pos(0, 0, FLOOR) * room
    room = chamfer(room.faces().sort_by(Axis.Z)[0].edges(), 1.0)
    b = s - room + (collars() - box(0.5, L - .5, -W, W, -1, H + 1) - box(-9, L + 9, -W, W, SEAM, H + 9))
    for x, y in ((SCREW_X, SCREW_Y), (SCREW_X, -SCREW_Y)): b += cyl(x, y, 1, POST_Z, POST_R)
    xl, xr, ya = XB - CLR, XB + PCB_W + CLR, YB + PCB_L
    for x0, x1, u0, u1 in ((xl - 1.6, xl, xl - 1.6, XB + 1.5), (xr, xr + 1.6, XB + PCB_W - 1.5, xr + 1.6)):      # corner seats at the antenna end
        b += box(u0, u1, ya - 2.0, IW / 2 + .5, 1, ZB) + box(x0, x1, ya - 2.0, IW / 2 + .5, 1, ZT + .8)
    b += box(XU - 2.5, XU + 2.5, -IW / 2 - .5, YB + 4.5, 1, ZB)                                                 # seat under the USB socket
    # lanyard eye in the free corner
    k = R_IN * (1 - 1 / sqrt(2)); ex, ey = k - 1.55, W / 2 - k + 1.55
    ring = chamfer(cyl(ex, ey, 0, 3.4, 3.6).faces().filter_by(Plane.XY).edges(), .6)
    b += ring - extrude(outline(WALL), H)
    b -= chamfer_hole(ex, ey, 1.55, 3.4)
    # holes
    b -= xcyl(-3, END + .5, 0, JZ, HOLE_D / 2)
    for s_ in (1, -1): b -= xcyl(L - END - .5, L + 3, s_ * JACK_PITCH / 2, JZ, HOLE_D / 2)
    for s_ in (1, -1):
        b -= cyl(SCREW_X, s_ * SCREW_Y, -1, 9, THRU_D / 2) + cyl(SCREW_X, s_ * SCREW_Y, 0, HEAD_D / 2 - THRU_D / 2 + .25, HEAD_D / 2 + .25, THRU_D / 2)
    b -= usb_recess() + box(XU - USB_W / 2 - .2, XU + USB_W / 2 + .2, -W, YB + .01, ZT - .15, H + 1)
    b -= hook(.2)
    for x0 in (10.5, L - 17.5):                               # side grips
        for i in range(5):
            for s_ in (1, -1): b -= Pos(x0 + 1.8 * i, s_ * (W / 2 + .25), 6.2) * Rot(0, 0, 45) * Box(.92, .92, 6.4)
    return finish(b & box(-20, L + 20, -40, 40, -1, SEAM), "dongle_body")


def chamfer_hole(x, y, r, h): return cyl(x, y, -1, h + 1, r) + cyl(x, y, 0, .5, r + .5, r) + cyl(x, y, h - .5, h, r, r + .5)


def usb_recess():
    r = box(XU - PLUG_W / 2 - .45, XU + PLUG_W / 2 + .45, -W, RECESS_Y, ZU - PLUG_H / 2 - .3, SEAM + 3)
    r = fillet(r.edges().filter_by(Axis.Y).sort_by(Axis.Z)[:2], 2.2)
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
    s -= cyl(*LED, H - .3, H + 1, 2.9) - cyl(*LED, 0, H + 2, 2.4)
    # push tab over BOOT: U-shaped cut, thinned from inside
    x, y = BOOT; x0, x1, y0 = x - TAB_W / 2, x + TAB_W / 2, y - TAB_TIP
    s -= box(x0 - TAB_CUT, x1 + TAB_CUT, y0 - TAB_CUT, TAB_ROOT, SEAM - .01, H - TAB_T)
    u = fillet(box(x0 - TAB_CUT, x1 + TAB_CUT, y0 - TAB_CUT, TAB_ROOT, 0, H + 1).edges().filter_by(Axis.Z).sort_by(Axis.Y)[:2], 2.0 + TAB_CUT)
    s -= u - fillet(box(x0, x1, y0, TAB_ROOT + 1, -1, H + 2).edges().filter_by(Axis.Z).sort_by(Axis.Y)[:2], 2.0)
    s += cyl(x, y, ZT + BTN_H + NUB_GAP, H - TAB_T + .1, 1.2, 1.5)
    s -= cyl(x, y, H - .3, H + 1, 1.5)
    for s_ in (1, -1): s -= cyl(SCREW_X, s_ * SCREW_Y, 0, SCREW_L + .9, PILOT_D / 2)
    # labels
    s -= text("3DS IN", 11.6, 0) + text("MIDI", L - 10.0, JACK_PITCH / 2) + text("AUDIO", L - 10.0, -JACK_PITCH / 2) + text("USB", XU - 3, -9.0 + .3, 3.2)
    return finish(s, "dongle_lid")


def finish(p, name):
    so = p.solids()
    if len(so) != 1: print("WARNING", name, "has", len(so), "solids", [round(x.volume, 2) for x in so])
    r = max(so, key=lambda k: k.volume); r.label = name; return r


# ---------------- simple models of what goes inside
def lab(s, n, c): s = s if not hasattr(s, "solids") or len(s.solids()) != 1 else s.solids()[0]; s.label = n; s.color = Color(c); return s


def jack(x_end, y, d):
    """d = -1: the plug comes from -x"""
    f = lambda a, b: sorted((x_end - d * a, x_end - d * b))      # a, b measured inwards from the outer wall face
    b0, b1 = f(END, END + BODY_IN); t0, t1 = f(END - THREAD_L, END + .1); n0, n1 = f(-COLLAR - NUT_T, -COLLAR); g0, g1 = f(END + BODY_IN - .1, END + BODY_IN + LUG_L)
    s = xcyl(b0, b1, y, JZ, JACK_D / 2) + xcyl(t0, t1, y, JZ, THREAD_D / 2)
    for a in (90, 210, 330): s += box(g0, g1, y + 2.6 * cos(radians(a)) - .9, y + 2.6 * cos(radians(a)) + .9, JZ + 2.6 * sin(radians(a)) - .2, JZ + 2.6 * sin(radians(a)) + .2)
    s -= xcyl(*f(-9, 12), y, JZ, 1.8)
    n = Pos((n0 + n1) / 2, y, JZ) * Rot(0, 90, 0) * extrude(RegularPolygon(NUT_AF / 2, 6, major_radius=False), NUT_T / 2, both=True) - xcyl(n0 - 1, n1 + 1, y, JZ, THREAD_D / 2)
    return s, n


def make_parts():
    out = []
    for n, xe, y, d in JACKS:
        j, nut = jack(xe, y, d); out += [lab(j, "jack PJ-392 " + n, "#30343a"), lab(nut, "nut " + n, "#c9ccd1")]
    pcb = box(XB, XB + PCB_W, YB, YB + PCB_L, ZB, ZT)
    for i in range(8):
        for v in (PIN_EDGE, PCB_W - PIN_EDGE): pcb -= cyl(XB + v, YB + PIN_FIRST + i * PIN_PITCH, 0, 9, .5)
    out.append(lab(pcb, "SuperMini board", "#22252a"))
    u = box(XU - USB_W / 2, XU + USB_W / 2, RECESS_Y, RECESS_Y + USB_LEN, ZT, ZT + USB_H); u = fillet(u.edges().filter_by(Axis.Y), 1.4)
    out.append(lab(u - fillet(box(XU - 4.17, XU + 4.17, RECESS_Y - 1, RECESS_Y + 6, ZU - 1.28, ZU + 1.28).edges().filter_by(Axis.Y), 1.2), "USB-C socket", "#c9ccd1"))
    for n, (x, y) in (("BOOT", BOOT), ("RST", RST)): out.append(lab(box(x - 1.5, x + 1.5, y - 2, y + 2, ZT, ZT + 1.4) + cyl(x, y, ZT + 1, ZT + BTN_H, .8), "button " + n, "#d8dade"))
    out.append(lab(box(LED[0] - .4, LED[0] + .4, LED[1] - .8, LED[1] + .8, ZT, ZT + .6), "LED GPIO8", "#3b82f6"))
    out.append(lab(box(XU - 2.8, XU + 2.8, YB + 12, YB + 17.6, ZT, ZT + .9), "ESP32-C3", "#111418"))
    out.append(lab(box(XU - 3.5, XU + 3.5, YB + PCB_L - 2.3, YB + PCB_L - .3, ZT, ZT + 1), "antenna", "#b4372f"))
    for i in range(8):                                        # solder joints with cut wire ends
        for v in (PIN_EDGE, PCB_W - PIN_EDGE): out.append(lab(cyl(XB + v, YB + PIN_FIRST + i * PIN_PITCH, ZB - 1.0, ZT + 1.0, .85) - box(0, L, -30, 30, ZB, ZT), "joint", "#b8bcc2"))
    for k, (x, y, z) in enumerate(RES): out.append(lab(xcyl(x - 3.15, x + 3.15, y, z, 1.2) + xcyl(x - 4.4, x + 4.4, y, z, .3), f"resistor {k + 1}", "#d9b98a"))
    x, y, z = CAP; out.append(lab(xcyl(x - CAP_L / 2, x + CAP_L / 2, y, z, CAP_D / 2), "capacitor", "#2f4fa0"))
    for s_ in (1, -1):
        out.append(lab(cyl(SCREW_X, s_ * SCREW_Y, .15, 1.15, 1.9, 1.0) + cyl(SCREW_X, s_ * SCREW_Y, 1.1, .15 + SCREW_L, .8 if False else 1.0), "screw M2 x 10", "#aeb3ba"))
    return out


CAP_D, CAP_L = 5.0, 7.0
RES = [(13.4, 6.1, 3.7), (13.4, 9.0, 3.7), (13.4, 9.9, 6.5), (13.4, -6.1, 3.7), (13.4, -9.0, 3.7)]
CAP = (13.4, -8.2, 7.9 - .4)


def wire_space():
    """space kept free for wires: under the board and past the jack bodies"""
    return [lab(box(XB + 2.6, XB + PCB_W - 2.6, YB + 6.2, YB + PCB_L - 2.4, FLOOR + .1, ZB - .1), "wire space under the board", "#8fd3a8"),
            lab(box(XB + PCB_W + .3, XB + PCB_W + 5, -8, 8, JZ + 3.2, SEAM - .2), "wire space over the output lugs", "#8fd3a8")]


if __name__ == "__main__":
    print(f"case {L:.2f} x {W:.2f} x {H:.2f}  seam z {SEAM:.2f}  jack z {JZ:.2f}  board z {ZB:.2f}..{ZT:.2f}  BOOT {BOOT}  LED {LED}")
    body, lid = make_body(), make_lid(); parts = make_parts(); wires = wire_space()
    body.color, lid.color = Color("#5b4b8a"), Color("#cfc8e8")
    if "--quick" not in sys.argv:
        flip = Pos(0, 0, H) * Rot(180, 0, 0)
        lid_p = flip * copy.copy(lid); lid_p.label = "dongle_lid"
        export_step(body, f"{HERE}/dongle_body.step"); export_step(lid_p, f"{HERE}/dongle_lid.step")
        for p, n in ((body, "body"), (lid_p, "lid")): export_stl(p, f"{HERE}/dongle_{n}.stl", tolerance=.02, angular_tolerance=.15)
        export_step(Compound(label="dongle_assembly", children=[copy.copy(p) for p in [body, lid] + parts + wires]), f"{HERE}/dongle_assembly.step")
    if "--nocheck" not in sys.argv:
        import dongle_check; dongle_check.run(body, lid, parts, wires)
    if "--draw" in sys.argv:
        import dongle_check; dongle_check.draw(body, lid, parts)
