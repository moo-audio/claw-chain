#!/usr/bin/env python3
"""art.py - draws Claw Sidechain's screen artwork into assets/.

    python art.py            (needs Pillow and the MPC Plugin SDK; the PNGs are committed, so building does not)

The SDK is looked up in $MPC_SDK, ./sdk, ../mpc-plugin-builder-sdk and ../sdk/mpcsdk.

One touch page: three Q-Link columns of controls (Setup, Band, Dynamics) and a display in the fourth column.
  page_main.png     1280 x 628 page background: panels under the three Q-Link columns, and the display with a log
                    frequency axis (20 Hz .. 20 kHz) whose whole width is lit as the band
  low_strip.png     64 frames: darkens everything left of "Low" and draws its handle   (follows Low)
  high_strip.png    64 frames: darkens everything right of "High" and draws its handle (follows High)
  key_strip.png     25 frames: the key level meter, -60 .. 0 dB                        (follows Key Level)
  cut_strip.png     25 frames: the gain reduction meter, 0 .. 24 dB                     (follows Reduction)
  status_strip.png   4 frames: No Source / Linked / Sending / Link Busy                (follows Status)
  cat_punch.png      32 frames: the cat punches the speaker with the cut (Target)    (follows Cat)
  cat_groove.png     32 frames: the cat nods, the speaker pumps with the key (Source) (follows Cat)
  source_panel.png   static: what the band view shows in Source mode
Second page, SPECTRUM: the Band controls and a live 16-band analyzer.
  page_spectrum.png  background: grid, frequency labels, legend
  ruler_low/high.png 48 frames: the band edges on a ruler above the analyzer       (follow Low / High)
  ruler_source.png   static: covers the ruler in Source mode
  legend_*.png       static: the legend under the analyzer, one per Mode
  spec_out.png       64 frames: a band's bar, target after ducking; 0-31 grey, 32-63 lit inside Low..High
  spec_in.png        32 frames: inside the band, a red column up to the level before ducking (the cut zone)
  spec_key.png       32 frames: a band's key line (Source mode)
  The three spec_* strips are shared by all 32 band columns (one file each), each column following its own
  parameter ("Out n", "In n", "Key n").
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
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cat                                # noqa: E402  the mascot (drawings in art-src/cat)

OUT = os.path.join(HERE, "assets")

# Palette: night black, cow-white text, udder pink accent, warm band.
BG_TOP, BG_BOT = "ff15121a", "ff08070b"
PINK = "ffff5c93"
INK = "fff3eef2"
MUTED = "ffa89fae"
BAND_A, BAND_B = "ffffb347", "ffff5c93"     # band gradient (amber -> pink)
KEY_A, KEY_B = "ff5cf0b4", "ffffe066"       # key meter (mint -> yellow)
CUT_A, CUT_B = "ffff9a3c", "ffff3b5c"       # cut meter (orange -> red)

# Display geometry (page coordinates): the fourth column.
DISP = A.span_rect(3, 3)                    # x 973, y 35, 298 x 579
BX, BY, BW, BH = 412, 9, 214, 20           # band view: small, in the heading row of the Band group
# Source layout: one wide panel over Band, Dynamics and Monitor (their controls are hidden on a Source), with the
# cat big in the middle and a footer row: KEY meter | a note.
QX, QY, QW, QH = 322, 0, 958, 628           # the cover, page coordinates (columns 1..3 and their headings)
GX2, GY2, GW2, GH2 = 562, 86, 480, 388      # the cat (16 frames: 480 x 388 x 4 x 16 = 11.9 MB)
SKX, SKY = 352, 532                         # KEY meter on a Source
KX, KY, KW, KH = 988, 74, 268, 44           # key meter
CX, CY, CW, CH = 988, 158, 268, 44          # cut meter
SX, SY, SW, SH = 988, 216, 268, 392         # the cat's stage
DW, DH = SW - 2, 340                        # the cat picture (follows Cat), at the bottom of the stage:
DX, DY = SX + 1, SY + SH - 1 - DH           #   266 x 340 x 4 x 32 frames = 11.6 MB, under the 12 MB per strip
TX, TY, TW, TH = 1132, 2, 136, 30           # status, in the column's heading row
# Envelope graph in the Dynamics group (the slot Meters had): attack | hold | release, and the threshold line.
EX, EY, EW, EH = 676, 508, 252, 88
EAW, EHW = 92, 18                           # attack part, hold part; release takes the rest
ERW = EW - EAW - EHW
E_TOP, E_BOT = 22, EH - 6                   # curve from E_BOT (nothing) up to E_TOP (full)
ENV_FRAMES = 32
F_LO, F_HI = 20.0, 20000.0
BAND_FRAMES, METER_FRAMES = 64, 25


def fx(f):
    """x inside the band view for a frequency (log axis, same mapping as the Low/High parameters)."""
    return BW * math.log(f / F_LO) / math.log(F_HI / F_LO)


# ---- page background --------------------------------------------------------------------------------------------
def page(path, col_titles):
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    c.gradient(BG_TOP, BG_BOT)
    c.glow(260, 80, 520, "ff3a1830", 0.8)
    c.glow(1100, 560, 480, "ff2a1426", 0.6)
    for col, title in enumerate(col_titles):
        x, y, w, h = A.column_rect(col)
        c.panel((x, y, w, h), radius=14, fill="b0120e16", outline="40ff5c93", top_light="18ffffff", shadow=8)
        c.heading(title, x + 12, 9, PINK, 17, rule_to=None if title == "Band" else x + w - 4)

    x, y, w, h = DISP
    c.panel((x, y, w, h), radius=16, fill="ff09080c", outline="55ff5c93", width=1.5, shadow=10)
    c.heading("Monitor", x + 12, 9, PINK, 17, rule_to=TX - 6)

    # band view, in the style of the envelope graph: a bright line with a soft fill on black; the masks dim what
    # is outside Low..High
    c.panel((BX - 2, BY - 2, BW + 4, BH + 4), radius=5, fill="ff000000", outline="30ffffff")
    for f in (100, 1000, 10000):
        gx = BX + fx(f)
        c.line([(gx, BY), (gx, BY + BH)], "1cffffff", 1.0)
    c.gradient(A.with_alpha(BAND_A, 110), A.with_alpha(BAND_B, 110), rect=(BX, BY + 5, BW, BH - 5), horizontal=True)
    c.line([(BX, BY + 5), (BX + BW, BY + 5)], BAND_B, 2.0, glow=2.0)

    # envelope graph (Target): box, grid, the hold part; attack, release and threshold are strips over it
    c.panel((EX - 2, EY - 2, EW + 4, EH + 4), radius=6, fill="ff000000", outline="30ffffff")
    for gy in (E_TOP, (E_TOP + E_BOT) / 2):
        c.line([(EX, EY + gy), (EX + EW, EY + gy)], "14ffffff", 1.0)
    for gx in (EAW, EAW + EHW):
        c.line([(EX + gx, EY + E_TOP - 4), (EX + gx, EY + EH)], "1cffffff", 1.0)
    c.text("ATTACK", EX + 6, EY + 3, 15, MUTED, "SemiBold")
    c.text("RELEASE", EX + EW - 6, EY + 3, 15, MUTED, "SemiBold", "ra")
    c.polygon([(EX + EAW, EY + E_TOP), (EX + EAW + EHW, EY + E_TOP), (EX + EAW + EHW, EY + E_BOT), (EX + EAW, EY + E_BOT)],
              fill=A.with_alpha(PINK, 60))
    c.line([(EX + EAW, EY + E_TOP), (EX + EAW + EHW, EY + E_TOP)], PINK, 2.0, glow=2.0)

    # meters: captions and scales
    c.text("KEY", KX, KY - 30, 22, INK, "SemiBold")
    c.text("-30", KX + KW * 0.5, KY - 30, 22, MUTED, "Regular", "ma")
    c.text("0 dB", KX + KW, KY - 30, 22, MUTED, "Regular", "ra")
    c.panel((KX - 2, KY - 2, KW + 4, KH + 4), radius=6, fill="ff000000", outline="30ffffff")
    c.text("CUT", CX, CY - 30, 22, INK, "SemiBold")
    c.text("12", CX + CW * 0.5, CY - 30, 22, MUTED, "Regular", "ma")
    c.text("24 dB", CX + CW, CY - 30, 22, MUTED, "Regular", "ra")
    c.panel((CX - 2, CY - 2, CW + 4, CH + 4), radius=6, fill="ff000000", outline="30ffffff")
    # the cat's stage
    c.panel((SX, SY, SW, SH), radius=12, fill="ff0f0c12", outline="40ffffff", width=1.5)
    c.save(path)


# ---- strips -----------------------------------------------------------------------------------------------------
def mask_strip(path, low_side):
    frames = []
    for k in range(BAND_FRAMES):
        x = k / (BAND_FRAMES - 1) * BW
        c = A.Canvas(BW, BH)
        if low_side and x > 0.5:
            c.rect((0, 0, x, BH), "e0060509")
        if not low_side and x < BW - 0.5:
            c.rect((x, 0, BW - x, BH), "e0060509")
        hx = min(max(x, 2), BW - 2)
        c.line([(hx, 0), (hx, BH)], INK, 1.5, glow=2.0, glow_colour=PINK)
        tw = 6                                 # a small tab at the top, pointing into the band
        tip = hx + tw if low_side else hx - tw
        c.polygon([(hx, 0), (tip, 0), (hx, tw)], fill=INK)
        frames.append(c)
    A.film_strip(frames, path)


def _env_curve(c, w, pts):
    """One envelope part: soft fill under the curve and the bright line (same look as the band view)."""
    c.polygon(pts + [(w, E_BOT), (0, E_BOT)], fill=A.with_alpha(PINK, 60))
    c.line(pts, PINK, 2.0, glow=2.0)


def env_attack_strip(path):
    """Attack: how the cut rises when the key comes in. Window 100 ms; the curve is the one-pole rise for the
    Attack time (0.5..100 ms, log), scaled to reach the top at the end of the window."""
    frames = []
    for k in range(ENV_FRAMES):
        tau = 0.5 * (100.0 / 0.5) ** (k / (ENV_FRAMES - 1))
        T = 100.0
        c = A.Canvas(EAW, EH)
        pts = []
        for i in range(0, EAW * 2 + 1):
            t = i / (EAW * 2) * T
            v = (1 - math.exp(-t / tau)) / (1 - math.exp(-T / tau))
            pts.append((i / 2, E_BOT - v * (E_BOT - E_TOP)))
        _env_curve(c, EAW, pts)
        frames.append(c)
    A.film_strip(frames, path)


def env_release_strip(path):
    """Release: how the cut lets go when the key stops. Window 1 s; one-pole fall for the Release time
    (10..1000 ms, log)."""
    frames = []
    for k in range(ENV_FRAMES):
        tau = 10.0 * (1000.0 / 10.0) ** (k / (ENV_FRAMES - 1))
        T = 1000.0
        c = A.Canvas(ERW, EH)
        pts = []
        for i in range(0, ERW * 2 + 1):
            t = i / (ERW * 2) * T
            pts.append((i / 2, E_BOT - math.exp(-t / tau) * (E_BOT - E_TOP)))
        _env_curve(c, ERW, pts)
        frames.append(c)
    A.film_strip(frames, path)


def env_threshold_strip(path):
    """Threshold (-60..0 dB) as a dashed line across the graph: the key has to rise above it to cut."""
    frames = []
    for k in range(ENV_FRAMES):
        thr = -60.0 + 60.0 * k / (ENV_FRAMES - 1)
        y = E_BOT - (thr + 60.0) / 60.0 * (E_BOT - E_TOP)
        c = A.Canvas(EW, EH)
        x = 0
        while x < EW:
            c.line([(x, y), (min(x + 6, EW), y)], A.with_alpha(KEY_A, 230), 1.5)
            x += 10
        frames.append(c)
    A.film_strip(frames, path)


def meter_strip(path, w, h, col_a, col_b):
    frames = []
    segs = 24
    sw = w / segs
    for k in range(METER_FRAMES):
        lit = int(round(k / (METER_FRAMES - 1) * segs))
        c = A.Canvas(w, h)
        for s in range(segs):
            col = A.mix(col_a, col_b, s / (segs - 1)) if s < lit else "22ffffff"
            c.rect((s * sw + 1.5, 4, sw - 3, h - 8), col)
        frames.append(c)
    A.film_strip(frames, path)


def status_strip(path):
    """The status, in the heading row of the display column: a coloured dot and the state."""
    states = [("NO SOURCE", "ff6a6070"), ("LINKED", KEY_A), ("SENDING", PINK), ("LINK BUSY", CUT_B)]
    frames = []
    for title, col in states:
        c = A.Canvas(TW, TH)
        tw = A.font(17, "SemiBold").getlength(title)
        c.dot(TW - 2 - tw - 14, TH / 2 + 1, 6, col, glow=4.0)      # the dot right before the word
        c.text(title, TW - 2, 7, 17, INK, "SemiBold", "ra")
        frames.append(c)
    A.film_strip(frames, path)


def cat_strips(punch_path, groove_path, frames=32):
    """The mascot (cat.py): punches the speaker with the cut on a Target, grooves with the key on a Source."""
    from PIL import Image, ImageDraw
    mask = Image.new("L", (DW * 4, DH * 4), 0)   # the stage's rounded bottom corners
    ImageDraw.Draw(mask).rounded_rectangle([2, -80, DW * 4 - 3, DH * 4 - 3], radius=11 * 4, fill=255)
    mask = mask.resize((DW, DH), Image.LANCZOS)

    def clip(img):
        img.putalpha(ImageChops.multiply(img.getchannel("A"), mask))
        return img

    from PIL import ImageChops
    stage = cat.Stage(DW, DH)
    A.film_strip([clip(stage.punch(i, frames)) for i in range(frames)], punch_path)
    big = cat.Stage(GW2, GH2)                   # on a Source the cat stands big in the middle, 16 frames
    A.film_strip([big.groove(i, 16) for i in range(16)], groove_path)


def _source_panel(c, x, y, w, h):
    c.panel((x, y, w, h), radius=16, fill="ff09080c", outline="55ff5c93", width=1.5, shadow=10)
    c.heading("Source", x + 12, 9, PINK, 17, rule_to=TX - 6)


def _bg(c):
    c.gradient(BG_TOP, BG_BOT)
    c.glow(260, 80, 520, "ff3a1830", 0.8)
    c.glow(1100, 560, 480, "ff2a1426", 0.6)


def source_cover(path):
    """MAIN page, drawn over the right three columns while Mode is Source: a pointer to the SOURCE page (a Source's
    knobs, its key meter and the cat live there, with Q-Links of their own)."""
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    _bg(c)
    x, y, w, h = A.span_rect(1, 3)
    _source_panel(c, x, y, w, h)
    cx = x + w / 2
    c.text("This track is the key.", cx, 236, 34, INK, "SemiBold", "ma")
    c.text("Its Link, Send level and key meter are on the SOURCE page.", cx, 292, 22, MUTED, "Regular", "ma")
    c.text("Targets on the same Link make room for it.", cx, 330, 22, MUTED, "Regular", "ma")
    c.image().crop((QX, QY, QX + QW, QY + QH)).save(path, optimize=True)


def source_page(path):
    """SOURCE page: Setup column (Mode, Link, Send: the page's only Q-Links) and the Source panel: the cat big in the
    middle, a footer with the KEY meter (the key as sent) and a note."""
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    _bg(c)
    x, y, w, h = A.column_rect(0)
    c.panel((x, y, w, h), radius=14, fill="b0120e16", outline="40ff5c93", top_light="18ffffff", shadow=8)
    c.heading("Setup", x + 12, 9, PINK, 17, rule_to=x + w - 4)
    x, y, w, h = A.span_rect(1, 3)
    _source_panel(c, x, y, w, h)
    c.glow(GX2 + GW2 / 2, GY2 + GH2 - 20, 260, "ff3a1830", 0.7)          # a soft spot under the cat
    c.line([(x + 16, 486), (x + w - 16, 486)], "26ffffff", 1.0)            # footer rule
    c.text("KEY", SKX, SKY - 30, 22, INK, "SemiBold")
    c.text("-30", SKX + KW * 0.5, SKY - 30, 22, MUTED, "Regular", "ma")
    c.text("0 dB", SKX + KW, SKY - 30, 22, MUTED, "Regular", "ra")
    c.panel((SKX - 2, SKY - 2, KW + 4, KH + 4), radius=6, fill="ff000000", outline="30ffffff")
    c.text("This track is the key; it plays unchanged.", 700, 500, 22, INK)
    c.text("Targets on the same Link make room for it.", 700, 534, 20, MUTED)
    c.text("Send: how hard it pushes them.", 700, 564, 20, MUTED)
    c.save(path)


NX, NY, NW, NH = 336, 38, 932, 572          # SOURCE page, Target mode: the note over the Source panel's inside


def source_note(path):
    """SOURCE page while Mode is Target: covers the cat and the meter with a short note."""
    c = A.Canvas(NW, NH)
    c.panel((0, 0, NW, NH), radius=14, fill="ff09080c")
    c.text("This track is a Target.", NW / 2, 214, 34, INK, "SemiBold", "ma")
    c.text("Set Mode to Source to make it the key for its Link.", NW / 2, 270, 22, MUTED, "Regular", "ma")
    c.save(path)


# ---- SPECTRUM page -----------------------------------------------------------------------------------------------
SPEC = A.span_rect(1, 3)                    # x 333, y 35, 938 x 579
RX, RY, RW, RH = 352, 56, 900, 40           # ruler with the Low / High band edges
GX, GY, GW, GH = 352, 104, 900, 352         # bar area (leaves a footer row for the Live view switch)
NB, LEVELS = 32, 32                         # bands, level steps (must match the plugin)
BAR_W = 28                                  # each band picture is 28 px wide at x = GX + round(b * GW / NB)
LIT_A, LIT_B = "ffffb347", "ffff5c93"       # target after ducking, inside Low..High
DIM = "ff5a5262"                            # target after ducking, outside the band
CUT = "ffff2d55"                            # the part of the band the key cuts away
KEYC = "ff5cf0b4"                           # key


def band_x(b):
    return GX + int(round(b * GW / NB))


def level_y(i):
    """Top of a column at level step i (1..LEVELS-1) inside a band picture of height GH."""
    return GH - 4 - (GH - 8) * i / (LEVELS - 1)


def spectrum_page(path):
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    c.gradient(BG_TOP, BG_BOT)
    c.glow(260, 80, 520, "ff3a1830", 0.8)
    c.glow(1100, 560, 480, "ff2a1426", 0.6)
    x, y, w, h = A.column_rect(0)
    c.panel((x, y, w, h), radius=14, fill="b0120e16", outline="40ff5c93", top_light="18ffffff", shadow=8)
    c.heading("Band", x + 12, 9, PINK, 17, rule_to=x + w - 4)
    x, y, w, h = SPEC
    c.panel((x, y, w, h), radius=16, fill="ff09080c", outline="55ff5c93", width=1.5, shadow=10)
    c.heading("Live spectrum", x + 12, 9, PINK, 17, rule_to=x + w - 4)
    # ruler track
    c.panel((RX - 2, RY - 2, RW + 4, RH + 4), radius=6, fill="ff000000", outline="30ffffff")
    c.gradient(BAND_A, BAND_B, rect=(RX, RY, RW, RH), horizontal=True)
    c.rect((RX, RY, RW, RH), "70140c14")
    # bar area: horizontal level lines every 4 steps (8 dB), vertical lines at the decades
    c.panel((GX - 2, GY - 2, GW + 4, GH + 4), radius=6, fill="ff050407", outline="30ffffff")
    for i in range(4, LEVELS, 4):
        ly = GY + level_y(i)
        c.line([(GX, ly), (GX + GW, ly)], "18ffffff", 1.0)
    axis = lambda f: GX + GW * math.log(f / F_LO) / math.log(F_HI / F_LO)
    for f in (50, 100, 200, 500, 1000, 2000, 5000, 10000):
        c.line([(axis(f), GY), (axis(f), GY + GH)], "14ffffff", 1.0)
    for f, lab in [(20, "20"), (50, "50"), (100, "100"), (200, "200"), (500, "500"), (1000, "1k"), (2000, "2k"),
                   (5000, "5k"), (10000, "10k"), (20000, "20k")]:
        anchor = "la" if f == 20 else ("ra" if f == 20000 else "ma")
        c.text(lab, axis(f), GY + GH + 8, 22, MUTED, "Regular", anchor)
    # the legend is drawn per mode (legend_target.png / legend_source.png), shown over this area
    # what the Live view switch (in the slot at the right of the footer) does
    # outside the switch's slot (x 983..1261), so it never runs into the switch however the MPC draws it
    c.text("Live view: meters, spectrum, cat  >", 968, 566, 18, MUTED, "Regular", "ra")
    c.save(path)


def ruler_strip(path, low_side, frames_n=48):
    frames = []
    for k in range(frames_n):
        x = k / (frames_n - 1) * RW
        c = A.Canvas(RW, RH)
        if low_side and x > 0.5:
            c.rect((0, 0, x, RH), "e0060509")
        if not low_side and x < RW - 0.5:
            c.rect((x, 0, RW - x, RH), "e0060509")
        hx = min(max(x, 2), RW - 2)
        c.line([(hx, 0), (hx, RH)], INK, 3.0, glow=4.0, glow_colour=PINK)
        tip = hx + 12 if low_side else hx - 12
        c.polygon([(hx, 0), (tip, 0), (hx, 12)], fill=INK)
        frames.append(c)
    A.film_strip(frames, path)


LEG_X, LEG_Y, LEG_W, LEG_H = GX, 500, 630, 32  # legend under the analyzer (Live view switch to its right)


def legend_target(path):
    """Legend for a Target: what the bars and the red zone mean."""
    c = A.Canvas(LEG_W, LEG_H)
    c.gradient(LIT_B, LIT_A, rect=(0, 8, 24, 16))
    c.text("In band (after cut)", 32, 5, 20, INK)
    c.rect((262, 8, 24, 16), DIM)
    c.text("Outside the band", 294, 5, 20, INK)
    c.rect((468, 8, 24, 16), A.with_alpha(CUT, 150))
    c.line([(468, 9), (492, 9)], CUT, 3.0)
    c.text("Cut by the key", 500, 5, 20, INK)
    c.save(path)


def legend_source(path):
    """Legend for a Source: only the key line."""
    c = A.Canvas(LEG_W, LEG_H)
    c.line([(0, 17), (24, 17)], KEYC, 4.0, glow=3.0)
    c.text("Key: this track's sound, sent to the Targets", 32, 5, 20, INK)
    c.save(path)


def ruler_source(path):
    """Covers the ruler in Source mode: a Source has no band, it only sends its sound."""
    c = A.Canvas(RW, RH)
    c.rect((0, 0, RW, RH), "ff0b090e")
    c.text("SOURCE  -  the key's own spectrum, sent to every Target on this Link", RW / 2, 7, 22, MUTED, "Regular", "ma")
    c.save(path)


def bar_strip(path):
    """Target after ducking: frames 0..31 grey (outside the band), 32..63 lit (inside Low..High)."""
    frames = []
    for lit in (False, True):
        for i in range(LEVELS):
            c = A.Canvas(BAR_W, GH)
            if i > 0:
                top = level_y(i)
                if lit:
                    c.gradient(LIT_B, LIT_A, rect=(3, top, BAR_W - 6, GH - top))
                else:
                    c.rect((3, top, BAR_W - 6, GH - top), DIM)
            frames.append(c)
    A.film_strip(frames, path)


def ghost_strip(path):
    """Inside the band, the level BEFORE ducking: a red column with a bright cap. The bar (level after ducking) is
    drawn over it, so the red part left visible is exactly what the key cut away."""
    frames = []
    for i in range(LEVELS):
        c = A.Canvas(BAR_W, GH)
        if i > 0:
            top = level_y(i)
            c.rect((3, top, BAR_W - 6, GH - top), A.with_alpha(CUT, 170))
            c.line([(3, top + 1), (BAR_W - 3, top + 1)], CUT, 3.0, glow=3.0)
        frames.append(c)
    A.film_strip(frames, path)


def key_strip_bands(path):
    frames = []
    for i in range(LEVELS):
        c = A.Canvas(BAR_W, GH)
        if i > 0:
            top = level_y(i)
            c.line([(2, top), (BAR_W - 2, top)], KEYC, 4.0, glow=3.0)
        frames.append(c)
    A.film_strip(frames, path)


def main():
    os.makedirs(OUT, exist_ok=True)
    for old in ("page_duck.png", "page_dyn.png", "duck_dive.png", "duck_quack.png", "source_panel.png"):
        p = os.path.join(OUT, old)
        if os.path.exists(p):
            os.remove(p)
    page(os.path.join(OUT, "page_main.png"), ["Setup", "Band", "Dynamics"])
    mask_strip(os.path.join(OUT, "low_strip.png"), True)
    mask_strip(os.path.join(OUT, "high_strip.png"), False)
    meter_strip(os.path.join(OUT, "key_strip.png"), KW, KH, KEY_A, KEY_B)
    meter_strip(os.path.join(OUT, "cut_strip.png"), CW, CH, CUT_A, CUT_B)
    status_strip(os.path.join(OUT, "status_strip.png"))
    cat_strips(os.path.join(OUT, "cat_punch.png"), os.path.join(OUT, "cat_groove.png"))
    env_attack_strip(os.path.join(OUT, "env_attack.png"))
    env_release_strip(os.path.join(OUT, "env_release.png"))
    env_threshold_strip(os.path.join(OUT, "env_threshold.png"))
    source_cover(os.path.join(OUT, "source_cover.png"))
    source_page(os.path.join(OUT, "page_source.png"))
    source_note(os.path.join(OUT, "source_note.png"))
    spectrum_page(os.path.join(OUT, "page_spectrum.png"))
    ruler_strip(os.path.join(OUT, "ruler_low.png"), True)
    ruler_strip(os.path.join(OUT, "ruler_high.png"), False)
    ruler_source(os.path.join(OUT, "ruler_source.png"))
    legend_target(os.path.join(OUT, "legend_target.png"))
    legend_source(os.path.join(OUT, "legend_source.png"))
    bar_strip(os.path.join(OUT, "spec_out.png"))
    ghost_strip(os.path.join(OUT, "spec_in.png"))
    key_strip_bands(os.path.join(OUT, "spec_key.png"))
    for name in sorted(os.listdir(OUT)):
        print("  assets/" + name)


if __name__ == "__main__":
    main()
