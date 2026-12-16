"""duck.py - Ducker Pro's mascot: a duck with headphones on the water, drawn in code (no image files).

Two animations, each a film strip whose frame follows a parameter the plugin updates 25 times a second:

  dive(t)   Target: t = cut / Max range (0..1). The duck tips forward like a dabbling duck: calm at 0, head under
            the water and tail up at 1. The deeper the ducking, the deeper the dive.
  quack(t)  Source: t = key level (0..1). The duck opens its beak and sound rings come out, as loud as the key.

Everything is drawn at SS x size with PIL and reduced, so edges are smooth. art.py stacks the frames.
"""

import math

from PIL import Image, ImageDraw, ImageFilter

SS = 4   # supersampling

# palette (Ducker Pro)
BODY_A, BODY_B = (255, 196, 92), (255, 112, 140)      # amber -> pink, top -> bottom
BODY_DARK = (214, 78, 112)
WING_A, WING_B = (255, 150, 110), (226, 72, 118)
BEAK, BEAK_DARK = (255, 128, 46), (214, 86, 30)
EYE = (24, 14, 22)
PHONES, PHONES_RIM = (34, 28, 40), (255, 92, 147)
WATER_TOP, WATER_BOT = (42, 164, 196, 215), (14, 40, 70, 245)
FOAM = (220, 250, 255)
RING = (92, 240, 180)


def _bezier(p0, p1, p2, p3, n=24):
    pts = []
    for i in range(n + 1):
        t = i / n
        u = 1 - t
        pts.append((u * u * u * p0[0] + 3 * u * u * t * p1[0] + 3 * u * t * t * p2[0] + t * t * t * p3[0],
                    u * u * u * p0[1] + 3 * u * u * t * p1[1] + 3 * u * t * t * p2[1] + t * t * t * p3[1]))
    return pts


def _path(*segments):
    pts = []
    for seg in segments:
        pts += seg if not pts else seg[1:]
    return pts


def _circle(cx, cy, r, n=48):
    return [(cx + r * math.cos(2 * math.pi * i / n), cy + r * math.sin(2 * math.pi * i / n)) for i in range(n)]


def _ellipse(cx, cy, rx, ry, rot=0.0, n=48):
    c, s = math.cos(rot), math.sin(rot)
    out = []
    for i in range(n):
        a = 2 * math.pi * i / n
        x, y = rx * math.cos(a), ry * math.sin(a)
        out.append((cx + x * c - y * s, cy + x * s + y * c))
    return out


class _Pen:
    """Draws shapes in duck coordinates (facing right, origin at the body's centre on the water line, y down),
    rotated by `angle` (clockwise, radians) around the origin, then moved to (ox, oy) and scaled to pixels."""

    def __init__(self, img, ox, oy, scale, angle, pivot=(0.0, 0.0)):
        self.img, self.ox, self.oy, self.k, self.a = img, ox, oy, scale, angle
        self.c, self.s = math.cos(angle), math.sin(angle)
        self.px, self.py = pivot   # this duck point lands on (ox, oy) and the duck turns around it

    def tf(self, pts):
        out = []
        for x, y in pts:
            x, y = x - self.px, y - self.py
            out.append(((self.ox + (x * self.c - y * self.s) * self.k) * SS, (self.oy + (x * self.s + y * self.c) * self.k) * SS))
        return out

    def fill(self, pts, top, bottom=None):
        pts = self.tf(pts)
        mask = Image.new("L", self.img.size, 0)
        ImageDraw.Draw(mask).polygon(pts, fill=255)
        if bottom is None:
            layer = Image.new("RGBA", self.img.size, top + (255,) if len(top) == 3 else top)
        else:   # vertical gradient over the shape's own height on screen
            y0 = int(min(p[1] for p in pts)); y1 = int(max(p[1] for p in pts)) + 1
            grad = Image.new("RGBA", (1, max(1, y1 - y0)))
            for y in range(y1 - y0):
                t = y / max(1, y1 - y0 - 1)
                grad.putpixel((0, y), tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3)) + (255,))
            layer = Image.new("RGBA", self.img.size, (0, 0, 0, 0))
            layer.paste(grad.resize((self.img.size[0], y1 - y0)), (0, y0))
        self.img.paste(layer, (0, 0), mask)

    def line(self, pts, colour, width):
        ImageDraw.Draw(self.img).line(self.tf(pts), fill=colour, width=int(width * self.k * SS), joint="curve")


# ---- the duck, in duck units (body about 100 wide) ----------------------------------------------------------------
OUTLINE = (52, 18, 38)
BODY = _path(
    _bezier((-50, -30), (-42, -20), (-30, -14), (-12, -15)),    # tail tip -> back
    _bezier((-12, -15), (8, -16), (26, -12), (36, -2)),         # back -> chest
    _bezier((36, -2), (44, 8), (34, 20), (16, 21)),             # round chest
    _bezier((16, 21), (-2, 23), (-24, 22), (-36, 12)),          # belly
    _bezier((-36, 12), (-46, 4), (-50, -8), (-56, -24)),        # rump -> tail
    _bezier((-56, -24), (-55, -27), (-53, -29), (-50, -30)),
)
HEAD_C, HEAD_R = (22, -34), 20
WING = _path(
    _bezier((-30, -8), (-14, -16), (8, -12), (18, -2)),
    _bezier((18, -2), (10, 10), (-10, 12), (-24, 6)),
    _bezier((-24, 6), (-32, 2), (-38, -2), (-44, -10)),
    _bezier((-44, -10), (-38, -8), (-34, -8), (-30, -8)),
)
HIGHLIGHT = _ellipse(-8, -8, 22, 4, -0.08)
FOOT = [(-1.5, 0), (1.5, 0), (2, 6), (9, 12), (4, 11), (1, 15), (-2, 11), (-8, 13), (-2, 6)]   # webbed foot, ankle at 0,0


def _beak(open_):
    """Upper and lower bill, the lower one swung down by `open_` (0..1)."""
    upper = _path(_bezier((36, -40), (44, -42), (54, -41), (60, -37)),
                  _bezier((60, -37), (62, -35), (60, -32), (54, -32)),
                  _bezier((54, -32), (46, -32), (40, -31), (36, -30)))
    a = 0.6 * open_
    c, s = math.cos(a), math.sin(a)
    pivot = (37, -31)
    lower0 = _path(_bezier((37, -31), (44, -31), (52, -31), (56, -30)),
                   _bezier((56, -30), (57, -27), (52, -25), (46, -25)),
                   _bezier((46, -25), (42, -25), (39, -26), (37, -27)))
    lower = [(pivot[0] + (x - pivot[0]) * c - (y - pivot[1]) * s, pivot[1] + (x - pivot[0]) * s + (y - pivot[1]) * c)
             for x, y in lower0]
    return upper, lower


def _shape(pen, pts, top, bottom=None, width=2.2):
    pen.fill(pts, top, bottom)
    pen.line(pts + pts[:1], OUTLINE, width)


def _duck(pen, beak_open=0.0, kick=0.0):
    # feet under the belly (under water they are tinted; in a dive they kick in the air)
    for fx, ph in ((-8, 0.0), (8, 1.7)):
        a = 0.5 * math.sin(kick * 9 + ph) * min(1.0, kick * 3)
        c, s = math.cos(a), math.sin(a)
        _shape(pen, [(fx + 1.3 * (x * c - y * s), 17 + 1.3 * (x * s + y * c)) for x, y in FOOT], BEAK, BEAK_DARK, 1.6)
    _shape(pen, BODY, BODY_A, BODY_B)
    pen.fill(HIGHLIGHT, (255, 236, 190))
    _shape(pen, WING, WING_A, WING_B, 1.8)
    for k in range(3):   # wing feathers
        x = -36 + k * 9
        pen.line([(x, -1 + k * 0.5), (x + 9, 3 + k * 0.5)], BODY_DARK, 1.4)
    _shape(pen, _circle(*HEAD_C, HEAD_R, 64), (255, 206, 104), (255, 150, 120))
    pen.fill(_ellipse(16, -44, 7, 3, -0.4), (255, 240, 200))       # head highlight
    upper, lower = _beak(beak_open)
    _shape(pen, lower, BEAK_DARK, None, 1.6)
    _shape(pen, upper, BEAK, (240, 104, 40), 1.6)
    pen.fill(_ellipse(31, -38, 4.2, 5.2), EYE)                     # eye with a cool half lid
    pen.fill(_circle(32.4, -39.6, 1.5), (255, 255, 255))
    pen.line(_bezier((26, -43), (29, -45.5), (33, -45.5), (36, -43)), OUTLINE, 2.0)
    pen.fill(_ellipse(30, -28, 5, 3), (255, 120, 150))             # cheek
    # headphones: band over the top of the head, cup over the ear
    band = _bezier((12, -28), (2, -62), (34, -66), (34, -50))
    pen.line(band, OUTLINE, 6.0)
    pen.line(band, PHONES, 4.2)
    pen.line(band, PHONES_RIM, 1.3)
    _shape(pen, _ellipse(13, -30, 8, 11, 0.2), PHONES, None, 1.6)
    pen.fill(_ellipse(13, -30, 5, 8, 0.2), PHONES_RIM)
    pen.fill(_ellipse(13, -30, 3, 5.5, 0.2), (80, 40, 66))


def _water(img, w, y, t, rings=0.0):
    """Water from line y down, drawn over the duck so what is under it shows through, tinted."""
    W, H = img.size
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    amp = 1.6 + 3.0 * t
    pts = [(x * SS, (y + amp * math.sin(x / 14.0 + 1.3) + 0.8 * math.sin(x / 5.0)) * SS) for x in range(0, w + 1, 2)]
    poly = pts + [(W, H), (0, H)]
    mask = Image.new("L", img.size, 0)
    ImageDraw.Draw(mask).polygon(poly, fill=255)
    grad = Image.new("RGBA", (1, H))
    y0 = int(min(p[1] for p in pts))
    for yy in range(H):
        u = min(1.0, max(0.0, (yy - y0) / max(1, H - y0)))
        grad.putpixel((0, yy), tuple(int(WATER_TOP[i] + (WATER_BOT[i] - WATER_TOP[i]) * u) for i in range(4)))
    layer.paste(grad.resize(img.size), (0, 0), mask)
    d.line(pts, fill=FOAM + (230,), width=int(1.6 * SS), joint="curve")
    img.alpha_composite(layer)


def _ripples(img, cx, y, t):
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    for k in range(3):
        r = 16 + k * 14 + 22 * t
        a = int(170 * t * (1 - k / 3.2))
        if a <= 0:
            continue
        d.ellipse([(cx - r) * SS, (y - r * 0.18) * SS, (cx + r) * SS, (y + r * 0.18) * SS],
                  outline=FOAM + (a,), width=int(1.3 * SS))
    img.alpha_composite(layer)


def _splash(img, cx, y, t):
    """Droplets thrown up while the duck goes in (strongest half way)."""
    s = math.sin(math.pi * min(1.0, t * 1.4))
    if s <= 0.05:
        return
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))   # drawn apart and composited, so drops do not punch holes
    d = ImageDraw.Draw(layer)
    for k, (dx, h, r) in enumerate([(-20, 18, 2.6), (-8, 28, 3.0), (8, 24, 2.4), (20, 15, 2.2), (-30, 10, 2.0)]):
        x, yy = cx + dx * (0.7 + 0.5 * s), y - h * s
        d.ellipse([(x - r) * SS, (yy - r) * SS, (x + r) * SS, (yy + r) * SS], fill=FOAM + (int(230 * s),))
    img.alpha_composite(layer)


def frame_dive(t, w, h, water_y, scale=1.0):
    """Target: t = 0..1 of the cut. The duck tips forward around a point on the water, head first, tail and feet up."""
    img = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    e = t * t * (3 - 2 * t)                      # ease
    angle = math.radians(105) * e                # clockwise around the chest: head down, rump, tail and feet up
    pivot = (30.0, 6.0)                          # the front of the chest, at the water line
    px = w * 0.5 + 30 * scale - 4
    py = water_y + 6 * scale * (1 - e) - 2 + 20 * e   # at the bottom the head is under water
    _ripples(img, px + 4 * e, water_y, e)
    _duck(_Pen(img, px, py, scale, angle, pivot), kick=t)
    _water(img, w, water_y, e)
    _splash(img, px + 2, water_y, e)
    return img.resize((w, h), Image.LANCZOS)


def frame_quack(t, w, h, water_y, scale=1.0):
    """Source: t = 0..1 of the key level. Beak opens and sound rings come out of it."""
    img = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    cx, oy = w * 0.5 - 18, water_y - 6 - 3 * t
    pen = _Pen(img, cx, oy, scale, math.radians(-8) * t)   # head lifts a little when it quacks
    _duck(pen, beak_open=t)
    if t > 0.02:   # sound rings in front of the beak
        bx, by = pen.tf([(64, -32)])[0]
        bx /= SS; by /= SS
        d = ImageDraw.Draw(img)
        for k in range(3):
            r = 8 + k * 9
            a = int(255 * min(1.0, t * 1.6) * (1 - k / 3.5)) if t * 3 > k else 0
            if a > 0:
                d.arc([(bx - r) * SS, (by - r) * SS, (bx + r) * SS, (by + r) * SS], -45, 45,
                      fill=RING + (a,), width=int(2.2 * SS))
    _water(img, w, water_y, 0.15 + 0.3 * t)
    return img.resize((w, h), Image.LANCZOS)
