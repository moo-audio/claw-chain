"""cat.py - Claw Sidechain's mascot: a punk cat that punches a speaker as hard as the plugin cuts.

The drawings are in art-src/cat (white background). This file cuts them out and builds the film strips that the
main page shows; art.py calls it. Frames follow the read-only parameter Cat (id "duck", 0..31), which the plugin sets from
the gain reduction relative to Max Cut, so the cat moves with the signal and with Attack / Release.

Target (punch):  0-2 idle, three pictures the plugin rotates (each time the cat comes back to rest, and every few
                 seconds of rest); 3-7 winding up (cut up to half of Max Cut); 8-15 attack, 16-23 attack (max) and
                 24-31 rage, each over the upper half of the cut: strong hits take the three in turn.
                 Inside each pose the cat leans by degrees; when the paw lands the speaker jolts, its cone dents and
                 sound waves fly off it, stronger the deeper the cut.
Source (groove): the cat sits idle and nods with the key; the speaker pumps with the key level.
"""

import math
import os

from PIL import Image, ImageChops, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "art-src", "cat")
POSES = ["cat_idle", "cat_starting_attack", "cat_starting_attack_max", "cat_attack", "cat_attack_max",
         "cat_idle_2", "cat_idle_3", "cat_attack_rage"]
WAVE = (255, 92, 147)


def cut_out(img, light=226, pocket_top=0.30):
    """White background -> transparent. White that touches the border goes; so do closed pockets of background
    white in the top `pocket_top` of the picture (between the headphone band and the head), if they are big enough
    to be background and not a highlight. Lower down nothing closed is touched, so the belly, teeth, claws and eyes
    stay. The edge is pulled in a little so no white fringe shows on the dark panel."""
    img = img.convert("RGB")
    w, h = img.size
    r, g, b = img.split()
    lo = ImageChops.darker(ImageChops.darker(r, g), b)                    # min channel: high only for near-white
    hi = ImageChops.lighter(ImageChops.lighter(r, g), b)
    cand = ImageChops.multiply(lo.point(lambda v: 255 if v >= light else 0),
                               ImageChops.subtract(hi, lo).point(lambda v: 255 if v < 20 else 0))   # white, not cream
    framed = Image.new("L", (w + 2, h + 2), 255)
    framed.paste(cand, (1, 1))
    ImageDraw.floodfill(framed, (0, 0), 128)
    bg = framed.crop((1, 1, w + 1, h + 1)).point(lambda v: 255 if v == 128 else 0)
    if pocket_top > 0:
        # closed white left over in the top part; an opening (erode, dilate) drops thin lines and small highlights
        top = int(h * pocket_top)
        left = framed.crop((1, 1, w + 1, top + 1)).point(lambda v: 255 if v == 255 else 0)
        core = left.filter(ImageFilter.MinFilter(5))
        if core.getbbox():
            grown = core.filter(ImageFilter.MaxFilter(7))                  # back to size
            pockets = ImageChops.multiply(grown, left)                     # only the white inside it
            # and the pale antialiased rim around each pocket (light grey, not coloured), so no white hairline stays
            pale = ImageChops.multiply(lo.crop((0, 0, w, top)).point(lambda v: 255 if v >= 165 else 0),
                                       ImageChops.subtract(hi, lo).crop((0, 0, w, top)).point(lambda v: 255 if v < 30 else 0))
            rim = ImageChops.multiply(pockets.filter(ImageFilter.MaxFilter(5)), pale)
            full = Image.new("L", (w, h), 0)
            full.paste(ImageChops.lighter(pockets, rim), (0, 0))
            bg = ImageChops.lighter(bg, full)
    alpha = ImageChops.invert(bg).filter(ImageFilter.MinFilter(3)).filter(ImageFilter.GaussianBlur(0.8))
    out = img.convert("RGBA")
    out.putalpha(alpha)
    return out


def load():
    cats = [cut_out(Image.open(os.path.join(SRC, p + ".png"))) for p in POSES]
    box = None                                   # one crop for all poses, so the cat does not jump between them
    for c in cats:
        b = c.getchannel("A").point(lambda v: 255 if v > 24 else 0).getbbox()
        box = b if box is None else (min(box[0], b[0]), min(box[1], b[1]), max(box[2], b[2]), max(box[3], b[3]))
    cats = [c.crop(box) for c in cats]
    spk = cut_out(Image.open(os.path.join(SRC, "speaker.png")))
    spk = spk.crop(spk.getchannel("A").point(lambda v: 255 if v > 24 else 0).getbbox())
    return cats, spk


class Stage:
    """Everything scaled for one picture size: cat on the left sitting on the floor, the speaker on the right where
    the punching paw lands."""

    def __init__(self, w, h, ss=2):
        self.w, self.h, self.ss = w, h, ss
        cats, spk = load()
        W, H = w * ss, h * ss
        self.floor = H - 7 * ss
        # where the punch lands, measured on the unscaled attack pose: the paw tip (rightmost solid pixel in the
        # paw's rows; thin impact lines are skipped)
        a = cats[3].getchannel("A").load()
        cw, ch = cats[3].size
        tip, tip_y = 0, ch // 2
        for y in range(int(ch * 0.40), int(ch * 0.62)):
            for x in range(cw - 1, 12, -1):
                if a[x, y] > 200 and a[x - 6, y] > 200 and a[x - 12, y] > 200:
                    if x > tip:
                        tip, tip_y = x, y
                    break
        # size: as tall as the picture allows, unless the width runs out first. The speaker stands where the
        # paw lands and may run off the right edge by up to a third of its width.
        R = 0.62                                                # speaker height / cat height
        spk_w_per_cat_h = R * spk.width / spk.height
        # The tail tip may leave the picture on the left (up to 9% of the cat's width) and the speaker on the
        # right (up to half of it): the cat is what matters, so it gets the size.
        TAIL, SPK = 0.09, 0.50
        k_h = (H - 16 * ss) / ch
        k_w = (W - 2 * ss) / (tip - TAIL * cw + (1 - 0.16 - SPK) * spk_w_per_cat_h * ch)
        k = min(k_h, k_w)
        self.cat_x = -int(TAIL * cw * k)
        full = (tip + 0.84 * spk_w_per_cat_h * ch) * k          # cat (whole tail) to the speaker's right edge
        if full + 40 * ss <= W:                                 # room for all of it: centre, waves included
            self.cat_x = int((W - full) / 2 - 12 * ss)
        self.cats = [c.resize((round(c.width * k), round(c.height * k)), Image.LANCZOS) for c in cats]
        cat_h = self.cats[0].height
        self.spk = spk.resize((round(R * cat_h * spk.width / spk.height), round(R * cat_h)), Image.LANCZOS)
        self.tip_x = self.cat_x + int(tip * k)
        self.tip_y = self.floor - cat_h + int(tip_y * k)
        self.spk_x = self.tip_x - int(0.16 * self.spk.width)   # the paw sinks a little into the front face
        self.spk_y = self.floor - self.spk.height
        self.woofer = (self.spk_x + 0.36 * self.spk.width, self.spk_y + 0.63 * self.spk.height, 0.17 * self.spk.width)

    # ---- pieces ------------------------------------------------------------------------------------------------
    def _cat(self, img, pose, lean, squash=0.0, nod=0.0):
        """Pose, leaned by `lean` degrees (+ = forward) around the hips, squashed by `squash` (0..)."""
        c = self.cats[pose]
        if squash:
            c = c.resize((round(c.width * (1 + 0.5 * squash)), round(c.height * (1 - squash))), Image.LANCZOS)
        piv = (int(c.width * 0.35), c.height - 1)               # hips on the floor
        big = Image.new("RGBA", (c.width * 2, c.height * 2), (0, 0, 0, 0))
        big.paste(c, (c.width - piv[0], c.height - piv[1]))
        big = big.rotate(-(lean + nod), resample=Image.BICUBIC, center=(c.width, c.height))
        img.alpha_composite(big, (self.cat_x + piv[0] - c.width, self.floor - c.height))

    def _speaker(self, img, dx=0.0, dy=0.0, squash=0.0, tilt=0.0, pump=0.0, dent=0.0):
        s = self.spk
        if squash:
            s = s.resize((round(s.width * (1 - 0.6 * squash)), round(s.height * (1 + 0.25 * squash))), Image.LANCZOS)
        if tilt:
            s = s.rotate(-tilt, resample=Image.BICUBIC, expand=True)
        x = int(self.spk_x + dx + (self.spk.width - s.width) * 0.5)
        y = int(self.floor - s.height + dy)
        img.alpha_composite(s, (x, y))
        wx, wy, wr = self.woofer
        wx += dx + (self.spk.width - s.width) * 0.5; wy += dy
        d = ImageDraw.Draw(img)
        if pump > 0:      # the cone pushing out: a bright ring growing off the woofer
            r = wr * (1.0 + 0.25 * pump)
            d.ellipse([wx - r, wy - r, wx + r, wy + r], outline=WAVE + (int(200 * pump),), width=max(1, int(1.5 * self.ss)))
        if dent > 0:      # the cone pushed in: a dark shading inside the woofer
            r = wr * 0.8
            lay = Image.new("RGBA", img.size, (0, 0, 0, 0))
            ImageDraw.Draw(lay).ellipse([wx - r, wy - r, wx + r, wy + r], fill=(0, 0, 0, int(140 * dent)))
            img.alpha_composite(lay.filter(ImageFilter.GaussianBlur(r * 0.35)))

    def _waves(self, img, t, cx, cy, side=1, start=0.0):
        """Sound arcs flying to the right of the speaker, t = 0..1 strength."""
        if t <= 0:
            return
        lay = Image.new("RGBA", img.size, (0, 0, 0, 0))
        d = ImageDraw.Draw(lay)
        for k in range(3):
            if t * 3.2 < k + start:
                continue
            r = (12 + k * 11 + 12 * t) * self.ss
            a = int(255 * min(1.0, t * 1.5) * (1 - k / 3.6))
            d.arc([cx - r, cy - r, cx + r, cy + r], -125, -55, fill=WAVE + (a,), width=max(1, int((2.4 - 0.4 * k) * self.ss)))
        img.alpha_composite(lay)

    def _stars(self, img, t, x, y):
        """Impact burst where the paw meets the speaker."""
        if t <= 0:
            return
        d = ImageDraw.Draw(img)
        n = 7
        for i in range(n):
            a = -math.pi * 0.9 + i * (math.pi * 1.8 / (n - 1)) + 0.25
            r0, r1 = (5 + 2 * t) * self.ss, (9 + 10 * t) * self.ss
            d.line([x + r0 * math.cos(a) * 0.6, y + r0 * math.sin(a), x + r1 * math.cos(a) * 0.6, y + r1 * math.sin(a)],
                   fill=(255, 236, 150, int(255 * min(1.0, 1.5 * t))), width=max(1, int(1.6 * self.ss)))

    def _done(self, img):
        return img.resize((self.w, self.h), Image.LANCZOS)

    # ---- frames ------------------------------------------------------------------------------------------------
    def punch(self, i, n=32):
        """Target, frame i of 32. The plugin picks the frame (see the Cat parameter in the plugin):
             0..2   idle: three pictures (cat_idle, cat_idle_2, cat_idle_3), the plugin rotates them
             3..7   the cut from 7% to half of Max Cut: winding up, winding up more
             8..15  attack, the cut from half to all of Max Cut
            16..23  attack (max), 24..31 rage, the same depths: strong hits take the three in turn"""
        img = Image.new("RGBA", (self.w * self.ss, self.h * self.ss), (0, 0, 0, 0))
        hit = 0.0
        if i < 3:
            pose, lean = (0, 5, 6)[i], 0.0
        elif i < 8:
            t = 0.07 + (i - 3) / 4 * (0.4999 - 0.07)
            ranges = [(0.0, 0.07), (0.07, 0.30), (0.30, 0.5001)]
            pose = next(k for k, (a, b) in enumerate(ranges) if a <= t < b)
            a, b = ranges[pose]
            u = (t - a) / (b - a)
            lean = 0.0 if pose == 0 else -2.0 - 3.0 * u - (3.0 if pose == 2 else 0.0)   # winding up: lean back
        else:
            pose = (3, 4, 7)[(i - 8) // 8]
            u = ((i - 8) % 8) / 7                               # how deep inside the upper half of the cut
            hit = (0.45 + 0.55 * u) if pose == 3 else (0.65 + 0.35 * u)
            lean = 2.0 + 3.0 * u + (0.0 if pose == 3 else 2.0)  # punching: lean into it
        ss = self.ss
        if hit:
            push = (3 + 5 * hit) * ss
            self._speaker(img, dx=push, tilt=2.5 * hit + (0.0 if pose == 3 else 1.5 * u), squash=0.06 * hit, dent=hit)
            self._waves(img, hit, self.spk_x + 0.42 * self.spk.width + push, self.spk_y - 2 * ss)
        else:
            self._speaker(img)
        self._cat(img, pose, lean, squash=0.04 * hit)
        if hit:
            self._stars(img, hit, self.tip_x + (2 + 2 * hit) * ss, self.tip_y)
        return self._done(img)

    def groove(self, i, n=32):
        """Source, frame i of n (0 = silent key, n-1 = loud key): the cat nods, the speaker pumps."""
        img = Image.new("RGBA", (self.w * self.ss, self.h * self.ss), (0, 0, 0, 0))
        t = i / (n - 1)
        ss = self.ss
        self._speaker(img, pump=t, squash=-0.05 * t)
        self._waves(img, t, self.spk_x + 0.42 * self.spk.width, self.spk_y - 2 * ss)
        self._cat(img, 0, 0.0, squash=0.03 * t, nod=3.0 * t)
        return self._done(img)
