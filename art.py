#!/usr/bin/env python3
"""art.py - draws Moo Mother Ducker Pro's screen artwork into assets/.

    python art.py            (needs Pillow and the MPC Plugin SDK; the PNGs are committed, so building does not)

The SDK is looked up in $MPC_SDK, ./sdk, ../mpc-plugin-builder-sdk and ../sdk/mpcsdk.

What is drawn (all in the right half of the touch page, the "display"):
  page_duck.png / page_dyn.png   1280 x 628 page backgrounds: panels under the two Q-Link columns, and the display
                                  with a log frequency axis (20 Hz .. 20 kHz) whose whole width is lit as the band
  low_strip.png     32 frames: darkens everything left of "Low" and draws its handle   (follows Low)
  high_strip.png    32 frames: darkens everything right of "High" and draws its handle (follows High)
  key_strip.png     25 frames: the key level meter, -60 .. 0 dB                        (follows Key Level)
  cut_strip.png     25 frames: the gain reduction meter, 0 .. 24 dB                     (follows Reduction)
  status_strip.png   4 frames: No Source / Linked / Sending / Link Busy                (follows Status)
  source_panel.png   static: what the display shows in Source mode
The two masks over the lit band leave exactly Low..High lit: that is the ducked band, as on a spectrum ducker.
Each strip is kept under ~12 MB decoded (w x h x 4 x frames), the SDK's limit for MPC memory.
"""

import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def find_sdk():
    cands = [os.environ.get("MPC_SDK", ""), os.path.join(HERE, "sdk"),
             os.path.join(HERE, "..", "mpc-plugin-builder-sdk"), os.path.join(HERE, "..", "sdk", "mpcsdk")]
    for c in cands:
        if c and os.path.isfile(os.path.join(c, "tools", "skin_art.py")):
            return os.path.abspath(c)
    raise SystemExit("MPC Plugin SDK not found: set MPC_SDK to the folder you cloned it into")


sys.path.insert(0, os.path.join(find_sdk(), "tools"))
import skin_art as A                      # noqa: E402

OUT = os.path.join(HERE, "assets")

# Palette: night black, cow-white text, udder pink accent, warm band.
BG_TOP, BG_BOT = "ff15121a", "ff08070b"
PINK = "ffff5c93"
PINK_DIM = "60ff5c93"
INK = "fff3eef2"
MUTED = "ffa89fae"
BAND_A, BAND_B = "ffffb347", "ffff5c93"     # band gradient (amber -> pink)
KEY_A, KEY_B = "ff5cf0b4", "ffffe066"       # key meter (mint -> yellow)
CUT_A, CUT_B = "ffff9a3c", "ffff3b5c"       # cut meter (orange -> red)

# Display geometry (page coordinates).
DISP = A.span_rect(2, 3)                    # x 653, y 35, 618 x 579
BX, BY, BW, BH = 682, 84, 560, 140          # band view
KX, KY, KW, KH = 682, 300, 560, 40          # key meter
CX, CY, CW, CH = 682, 386, 560, 40          # cut meter
SX, SY, SW, SH = 682, 466, 560, 120         # status
F_LO, F_HI = 20.0, 20000.0
BAND_FRAMES, METER_FRAMES = 32, 25


def fx(f):
    """x inside the band view for a frequency (log axis, same mapping as the Low/High parameters)."""
    return BW * math.log(f / F_LO) / math.log(F_HI / F_LO)


# ---- page backgrounds -------------------------------------------------------------------------------------------
def page(path, col_titles):
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    c.gradient(BG_TOP, BG_BOT)
    c.glow(260, 80, 520, "ff3a1830", 0.8)
    c.glow(1100, 560, 480, "ff2a1426", 0.6)
    for col, title in enumerate(col_titles):
        x, y, w, h = A.column_rect(col)
        c.panel((x, y, w, h), radius=14, fill="b0120e16", outline="40ff5c93", top_light="18ffffff", shadow=8)
        if title:
            c.heading(title, x + 12, 9, PINK, 17, rule_to=x + w - 4)

    x, y, w, h = DISP
    c.panel((x, y, w, h), radius=16, fill="ff09080c", outline="55ff5c93", width=1.5, shadow=10)
    c.heading("Ducked band", x + 14, 9, PINK, 17, rule_to=x + w - 4)

    # band view: lit everywhere (the masks darken what is outside Low..High)
    c.panel((BX - 2, BY - 2, BW + 4, BH + 4), radius=6, fill="ff000000", outline="30ffffff")
    c.gradient(BAND_A, BAND_B, rect=(BX, BY, BW, BH), horizontal=True)
    c.rect((BX, BY, BW, BH), "a0140c14")      # tone it down so the masks read clearly
    # a stylised spectrum of the target: soft hills
    pts = []
    for i in range(0, BW + 1, 4):
        t = i / BW
        v = 0.55 + 0.25 * math.sin(t * 9.0 + 0.6) * math.exp(-t * 0.8) + 0.12 * math.sin(t * 23.0) - 0.35 * t
        pts.append((BX + i, BY + BH - max(0.08, min(0.95, v)) * BH))
    c.polygon(pts + [(BX + BW, BY + BH), (BX, BY + BH)], fill="70ffd9a8")
    c.line(pts, "ffffe3c4", 2.0, glow=2.0)
    # grid + labels
    for f, lab in [(20, "20"), (50, "50"), (100, "100"), (200, "200"), (500, "500"), (1000, "1k"),
                   (2000, "2k"), (5000, "5k"), (10000, "10k"), (20000, "20k")]:
        gx = BX + fx(f)
        c.line([(gx, BY), (gx, BY + BH)], "30ffffff", 1.0)
        anchor = "la" if f == 20 else ("ra" if f == 20000 else "ma")
        c.text(lab, gx, BY + BH + 8, 22, MUTED, "Regular", anchor)

    # meters: captions and scales
    c.text("KEY", KX, KY - 30, 22, INK, "SemiBold")
    c.text("-45", KX + KW * 0.25, KY - 30, 22, MUTED, "Regular", "ma")
    c.text("-30", KX + KW * 0.5, KY - 30, 22, MUTED, "Regular", "ma")
    c.text("-15", KX + KW * 0.75, KY - 30, 22, MUTED, "Regular", "ma")
    c.text("0 dB", KX + KW, KY - 30, 22, MUTED, "Regular", "ra")
    c.panel((KX - 2, KY - 2, KW + 4, KH + 4), radius=6, fill="ff000000", outline="30ffffff")
    c.text("CUT", CX, CY - 30, 22, INK, "SemiBold")
    c.text("6", CX + CW * 0.25, CY - 30, 22, MUTED, "Regular", "ma")
    c.text("12", CX + CW * 0.5, CY - 30, 22, MUTED, "Regular", "ma")
    c.text("18", CX + CW * 0.75, CY - 30, 22, MUTED, "Regular", "ma")
    c.text("24 dB", CX + CW, CY - 30, 22, MUTED, "Regular", "ra")
    c.panel((CX - 2, CY - 2, CW + 4, CH + 4), radius=6, fill="ff000000", outline="30ffffff")
    c.save(path)


# ---- strips -----------------------------------------------------------------------------------------------------
def mask_strip(path, low_side):
    frames = []
    for k in range(BAND_FRAMES):
        norm = k / (BAND_FRAMES - 1)
        x = norm * BW
        c = A.Canvas(BW, BH)
        if low_side:
            if x > 0.5:
                c.rect((0, 0, x, BH), "e0060509")
        else:
            if x < BW - 0.5:
                c.rect((x, 0, BW - x, BH), "e0060509")
        hx = min(max(x, 2), BW - 2)
        c.line([(hx, 0), (hx, BH)], INK, 3.0, glow=4.0, glow_colour=PINK)
        # a small grab tab at the top, pointing into the band
        tw = 16
        if low_side:
            c.polygon([(hx, 0), (hx + tw, 0), (hx, tw)], fill=INK)
        else:
            c.polygon([(hx, 0), (hx - tw, 0), (hx, tw)], fill=INK)
        frames.append(c)
    A.film_strip(frames, path)


def meter_strip(path, w, h, col_a, col_b):
    frames = []
    segs = 40
    for k in range(METER_FRAMES):
        norm = k / (METER_FRAMES - 1)
        c = A.Canvas(w, h)
        lit = int(round(norm * segs))
        sw = w / segs
        for s in range(segs):
            t = s / (segs - 1)
            col = A.mix(col_a, col_b, t)
            if s < lit:
                c.rect((s * sw + 1.5, 4, sw - 3, h - 8), col)
            else:
                c.rect((s * sw + 1.5, 4, sw - 3, h - 8), "22ffffff")
        frames.append(c)
    A.film_strip(frames, path)


def status_strip(path):
    states = [("NO SOURCE", "Put Moo Mother Ducker Pro on the key track, Mode: Source", "ff6a6070", MUTED),
              ("LINKED", "Receiving the key from the Source on this link", KEY_A, INK),
              ("SENDING", "This track is the key for every Target on this link", PINK, INK),
              ("LINK BUSY", "Another Source already sends on this link", CUT_B, INK)]
    frames = []
    for title, sub, col, ink in states:
        c = A.Canvas(SW, SH)
        c.panel((0, 0, SW, SH), radius=12, fill="ff0f0c12", outline=A.with_alpha(col, 140), width=1.5)
        c.dot(34, 40, 11, col, glow=6.0)
        c.text(title, 60, 22, 34, ink, "SemiBold")
        c.text(sub, 22, 76, 22, MUTED)
        frames.append(c)
    A.film_strip(frames, path)


def source_panel(path):
    c = A.Canvas(BW, BH)
    c.rect((0, 0, BW, BH), "ff0b090e")
    c.text("SOURCE", BW / 2, 24, 40, PINK, "SemiBold", "ma", glow=3.0)
    c.text("This track's sound is the key.", BW / 2, 78, 22, INK, "Regular", "ma")
    c.text("Set Mode: Target on the track to duck, same Link.", BW / 2, 106, 22, MUTED, "Regular", "ma")
    c.save(path)


def main():
    os.makedirs(OUT, exist_ok=True)
    page(os.path.join(OUT, "page_duck.png"), ["Setup", "Band"])
    page(os.path.join(OUT, "page_dyn.png"), ["Dynamics", ""])
    mask_strip(os.path.join(OUT, "low_strip.png"), True)
    mask_strip(os.path.join(OUT, "high_strip.png"), False)
    meter_strip(os.path.join(OUT, "key_strip.png"), KW, KH, KEY_A, KEY_B)
    meter_strip(os.path.join(OUT, "cut_strip.png"), CW, CH, CUT_A, CUT_B)
    status_strip(os.path.join(OUT, "status_strip.png"))
    source_panel(os.path.join(OUT, "source_panel.png"))
    for name in sorted(os.listdir(OUT)):
        print("  assets/" + name)


if __name__ == "__main__":
    main()
