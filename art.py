#!/usr/bin/env python3
"""art.py - draws Claw Chain's screen artwork into assets/.

    python art.py            (needs Pillow and the MPC Plugin SDK; the PNGs are committed, so building does not)

The SDK is looked up in $MPC_SDK, ./sdk, ../mpc-plugin-builder-sdk and ../sdk/mpcsdk.

Two touch pages. MAIN is the working page: Setup (Mode, Amount, Link, Level) and a monitor with Low / High under the
band view and Attack / Release under the envelope graph. CARVE has every Target knob around the live spectrum.

MAIN: the Setup column, and a monitor over the other three columns.
  page_main.png      background: Setup panel; Monitor panel with the band view, the envelope graph, KEY / CUT meters
                     and the cat's stage
  low/high_strip.png 64 frames: dim the band view outside Low..High                   (follow Low / High)
  env_attack/release.png  32 frames: the envelope graph                                (follow Attack, Release)
  key_strip.png      25 frames: the key level meter, -60 .. 0 dB                        (follows Key Level)
  cut_strip.png      25 frames: the gain reduction meter, 0 .. 48 dB                     (follows Reduction)
  status_strip.png    4 frames: No Key / Linked / Sending / Link Busy                (follows Status)
  cat_punch.png      32 frames: the cat punches the speaker with the cut (Target)       (follows Cat)
  source_cover.png   static, Source mode: covers the monitor with the Source view (the big cat, KEY meter, a note)
  cat_groove.png     16 frames: the big cat nods, the speaker pumps with the key (Source) (follows Cat)
CARVE: the live spectrum across the top; under it two rows, each one Q-Link group: Band (Low, High, Key Follow)
  and Envelope (Threshold, Attack, Release).
  page_carve.png     background: panels, grid, frequency labels
  ruler_low/high.png 48 frames: the band edges on a ruler above the analyzer          (follow Low / High)
  ruler_source.png, legend_*.png, carve_cover.png   static, per Mode
  spec_out.png       64 frames: a band's bar after the cut; 0-31 grey, 32-63 lit inside Low..High
  spec_in.png        32 frames: inside the band, a translucent mint column up to the level before the cut (the cut zone)
  spec_key.png       32 frames: a band's key bar, teal to mint (Source mode)
  spec_keymark.png   32 frames: Target, the key's level in a band (a glowing violet cap over the bars)
  legend_main/outside/cut/key.png   Target legend, one picture per item; the toggles 2 frames: shown / hidden
  The spec_* strips are shared by all 32 band columns, each column following its own parameter ("Out n" ...).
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
KEY_A, KEY_B = "ff8a4dff", "ffe6c4ff"       # key meter: violet -> pale violet, the key's colour (as on MONITOR)
CUT_A, CUT_B = "ff168f80", "ff8dffd8"       # cut meter: the key's colours, deep teal -> bright mint (red only for errors)
ERR = "ffff3b5c"                            # Link Busy

# MAIN geometry (page coordinates). The monitor spans columns 2..4; its right part is the meters and the cat.
MON = A.span_rect(1, 3)                     # x 333, y 35, 938 x 579
BX, BY, BW, BH = 362, 84, 568, 64           # band view: 568 x 64 x 4 x 64 frames = 9.3 MB; Low / High knobs under it
# Envelope graph: attack | hold | release (568 x 140 x 4 x 32 = 10.2 MB); Attack / Release
# knobs under it (the last row of slots)
EX, EY, EW, EH = 362, 344, 568, 140
EAW, EHW = 200, 36                          # attack part, hold part; release takes the rest
ERW = EW - EAW - EHW
E_TOP, E_BOT = 30, EH - 8                   # curve from E_BOT (nothing) up to E_TOP (full)
ENV_FRAMES = 32
# The right column: Threshold (row 1 slot), the KEY / CUT meters under it, the cat's stage (rows 2-4, full size).
KX, KY, KW, KH = 988, 186, 268, 24          # key meter
CX, CY, CW, CH = 988, 236, 268, 24          # cut meter
SX, SY, SW, SH = 988, 266, 268, 342         # the cat's stage
DW, DH = SW - 2, 340                        # the cat picture (follows Cat), as it always was:
DX, DY = SX + 1, SY + SH - 1 - DH           #   266 x 340 x 4 x 32 frames = 11.6 MB, under the 12 MB per strip
TX, TY, TW, TH = 1132, 2, 136, 30           # status, in the monitor's heading row
# Source view (MAIN, Mode Source): one panel over the monitor, the cat big in the middle, a footer: KEY | a note.
QX, QY, QW, QH = 322, 0, 958, 628           # the cover, page coordinates (columns 2..4 and their headings)
GX2, GY2, GW2, GH2 = 562, 86, 480, 388      # the cat (16 frames: 480 x 388 x 4 x 16 = 11.9 MB)
KMX, KMY = 352, 532                         # KEY meter on a Key (footer)
F_LO, F_HI = 20.0, 20000.0
BAND_FRAMES, METER_FRAMES = 64, 25


def fx(f):
    """x inside the band view for a frequency (log axis, same mapping as the Low/High parameters)."""
    return BW * math.log(f / F_LO) / math.log(F_HI / F_LO)


# ---- page background --------------------------------------------------------------------------------------------
def _bg(c):
    c.gradient(BG_TOP, BG_BOT)
    c.glow(260, 80, 520, "ff3a1830", 0.8)
    c.glow(1100, 560, 480, "ff2a1426", 0.6)


def _column(c, col, title):
    x, y, w, h = A.column_rect(col)
    c.panel((x, y, w, h), radius=14, fill="b0120e16", outline="40ff5c93", top_light="18ffffff", shadow=8)
    c.heading(title, x + 12, 9, PINK, 17, rule_to=x + w - 4)


def _display(c, rect, title, rule_to=None, indent=0):
    x, y, w, h = rect
    c.panel((x, y, w, h), radius=16, fill="ff09080c", outline="55ff5c93", width=1.5, shadow=10)
    c.heading(title, x + 12 + indent, 9, PINK, 17, rule_to=rule_to if rule_to is not None else x + w - 4)


def _freq_labels(c, x0, w, y, size, labels):
    axis = lambda f: x0 + w * math.log(f / F_LO) / math.log(F_HI / F_LO)
    for f, lab in labels:
        anchor = "la" if f == 20 else ("ra" if f == 20000 else "ma")
        c.text(lab, axis(f), y, size, MUTED, "Regular", anchor)


def page(path):
    """MAIN: the Setup column and the monitor: the band view with Low / High under it, the envelope graph with Attack /
    Release under it (copies of the MONITOR page's knobs, Target only), KEY / CUT meters and the cat."""
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    _bg(c)
    _column(c, 0, "Setup")
    _display(c, MON, "Ducking", rule_to=TX - 6)
    c.line([(966, 52), (966, 598)], "1affffff", 1.0)                   # the meters and the cat, on the right

    # band view: a bright line with a soft fill on black; the masks dim what is outside Low..High
    c.text("BAND", BX, BY - 38, 22, INK, "SemiBold")
    c.text("watch it work: MONITOR  >", BX + BW, BY - 36, 18, MUTED, "Regular", "ra")
    c.panel((BX - 2, BY - 2, BW + 4, BH + 4), radius=6, fill="ff000000", outline="30ffffff")
    for f in (100, 1000, 10000):
        gx = BX + fx(f)
        c.line([(gx, BY), (gx, BY + BH)], "1cffffff", 1.0)
    c.gradient(A.with_alpha(BAND_A, 110), A.with_alpha(BAND_B, 110), rect=(BX, BY + 8, BW, BH - 8), horizontal=True)
    c.line([(BX, BY + 8), (BX + BW, BY + 8)], BAND_B, 2.5, glow=2.5)
    _freq_labels(c, BX, BW, BY + BH + 6, 18, [(20, "20"), (100, "100"), (1000, "1k"), (10000, "10k"), (20000, "20k")])

    # envelope graph: box, grid, the hold part; attack and release are strips over it
    c.text("ENVELOPE", EX, EY - 38, 22, INK, "SemiBold")
    c.panel((EX - 2, EY - 2, EW + 4, EH + 4), radius=6, fill="ff000000", outline="30ffffff")
    for gy in (E_TOP, (E_TOP + E_BOT) / 2):
        c.line([(EX, EY + gy), (EX + EW, EY + gy)], "14ffffff", 1.0)
    for gx in (EAW, EAW + EHW):
        c.line([(EX + gx, EY + E_TOP - 4), (EX + gx, EY + EH)], "1cffffff", 1.0)
    c.text("ATTACK", EX + 8, EY + 5, 17, MUTED, "SemiBold")
    c.text("RELEASE", EX + EW - 8, EY + 5, 17, MUTED, "SemiBold", "ra")
    c.polygon([(EX + EAW, EY + E_TOP), (EX + EAW + EHW, EY + E_TOP), (EX + EAW + EHW, EY + E_BOT), (EX + EAW, EY + E_BOT)],
              fill=A.with_alpha(PINK, 60))
    c.line([(EX + EAW, EY + E_TOP), (EX + EAW + EHW, EY + E_TOP)], PINK, 2.0, glow=2.0)


    # meters: captions and scales
    c.text("KEY", KX, KY - 24, 18, INK, "SemiBold")
    c.text("-30", KX + KW * 0.5, KY - 24, 18, MUTED, "Regular", "ma")
    c.text("0 dB", KX + KW, KY - 24, 18, MUTED, "Regular", "ra")
    c.panel((KX - 2, KY - 2, KW + 4, KH + 4), radius=6, fill="ff000000", outline="30ffffff")
    c.text("CUT", CX, CY - 24, 18, INK, "SemiBold")
    c.text("24", CX + CW * 0.5, CY - 24, 18, MUTED, "Regular", "ma")
    c.text("48 dB", CX + CW, CY - 24, 18, MUTED, "Regular", "ra")
    c.panel((CX - 2, CY - 2, CW + 4, CH + 4), radius=6, fill="ff000000", outline="30ffffff")
    c.panel((SX, SY, SW, SH), radius=12, fill="ff0f0c12", outline="40ffffff", width=1.5)     # the cat's stage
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
        c.line([(hx, 0), (hx, BH)], INK, 2.5, glow=3.0, glow_colour=PINK)
        tw = 12                                # a small tab at the top, pointing into the band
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
    states = [("NO KEY", "ff8a8094"), ("LINKED", "ffc07aff"), ("SENDING", PINK), ("LINK BUSY", ERR)]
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


def source_cover(path):
    """MAIN, Mode Source: drawn over the monitor. A Key needs only the Setup column (Mode, Link), so the rest
    is the cat big in the middle and a footer with the KEY meter (the key as sent) and a note."""
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    _bg(c)
    _display(c, MON, "Key", rule_to=TX - 6)
    c.glow(GX2 + GW2 / 2, GY2 + GH2 - 20, 260, "ff3a1830", 0.7)          # a soft spot under the cat
    x, y, w, h = MON
    c.line([(x + 16, 486), (x + w - 16, 486)], "26ffffff", 1.0)            # footer rule
    c.text("KEY", KMX, KMY - 30, 22, INK, "SemiBold")
    c.text("-30", KMX + KW * 0.5, KMY - 30, 22, MUTED, "Regular", "ma")
    c.text("0 dB", KMX + KW, KMY - 30, 22, MUTED, "Regular", "ra")
    c.panel((KMX - 2, KMY - 2, KW + 4, KH + 4), radius=6, fill="ff000000", outline="30ffffff")
    c.text("This track is the key; it plays unchanged.", 700, 500, 22, INK)
    c.text("Targets on the same Link make room for it.", 700, 534, 20, MUTED)
    c.text("How hard: Threshold on each Target.", 700, 564, 20, MUTED)
    c.image().crop((QX, QY, QX + QW, QY + QH)).save(path, optimize=True)


# ---- CARVE page --------------------------------------------------------------------------------------------------
# Q-Link groups are rows: the spectrum fills the top three rows (no controls there), row 4 is the Band group
# (Low, High, Key Follow). Threshold, Attack and Release are on MAIN.
SPEC = (13, 35, 1254, 420)                  # the live spectrum display, full width over rows 1-3
GX, GY, GW, GH = 78, 78, 1169, 340          # bar area; the dB scale left of it
RX, RY, RW, RH = GX, 46, GW, 24             # ruler with the Low / High band edges, over the bars
NB, LEVELS = 32, 32                         # bands, level steps (must match the plugin)
BAR_W = 34                                  # each band picture is 34 px wide at x = GX + round(b * GW / NB)
LIT_A, LIT_B = "ffffb347", "ffff5c93"       # target after ducking, inside Low..High
DIM = "ff5a5262"                            # (old flat grey, unused)
DIM_A, DIM_B = "ff5c4a4c", "ff7a4a62"        # outside the band: the lit gradient faded to dusty rose (plays, not touched)
CUT = "ff78ebc8"                            # the part of the band the key cuts away: from the CUT meter's
                                            # gradient (82 %), as bright as the old mint
KEYC = "ff5cf0b4"                           # key


def band_x(b):
    return GX + int(round(b * GW / NB))


def level_y(i):
    """Top of a column at level step i (1..LEVELS-1) inside a band picture of height GH."""
    return GH - 4 - (GH - 8) * i / (LEVELS - 1)


ROW_PAD = 6


def _row_panel(c, rect, title, title_colour=PINK):
    x, y, w, h = rect
    c.panel((x, y, w, h), radius=14, fill="b0120e16", outline="40ff5c93", top_light="18ffffff", shadow=8)
    c.heading(title, x + 12, y - 25, title_colour, 17, rule_to=x + w - 4)


def _band_panel(c):
    _row_panel(c, A.row_rect(3, 0, 3, pad=ROW_PAD), "Band")


def spectrum_page(path):
    """CARVE: the live spectrum across the top; under it the Band row (Low, High, Key Follow) and the
    Envelope row (Threshold, Attack, Release). Each row is one Q-Link group."""
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    _bg(c)
    _display(c, SPEC, "Live spectrum", rule_to=legend_layout()[0][2] - 18)
    # ruler track
    c.panel((RX - 2, RY - 2, RW + 4, RH + 4), radius=6, fill="ff000000", outline="30ffffff")
    c.gradient(BAND_A, BAND_B, rect=(RX, RY, RW, RH), horizontal=True)
    c.rect((RX, RY, RW, RH), "70140c14")
    # bar area: horizontal level lines every 4 steps (8 dB), vertical lines at the decades
    c.panel((GX - 2, GY - 2, GW + 4, GH + 4), radius=6, fill="ff050407", outline="30ffffff")
    # dB grid: the top step is 0 dB, each step 2 dB; a line and a label every 12 dB, a faint line every 6 dB
    for i in range(LEVELS - 1, 0, -3):
        ly = GY + level_y(i)
        db = -(LEVELS - 1 - i) * 2
        major = db % 12 == 0
        c.line([(GX, ly), (GX + GW, ly)], "26ffffff" if major else "10ffffff", 1.0)
        if major:
            c.text(("%d" % db) if db else "0 dB", GX - 8, ly - 10, 17, MUTED, "Regular", "ra")
    axis = lambda f: GX + GW * math.log(f / F_LO) / math.log(F_HI / F_LO)
    for f in (50, 100, 200, 500, 1000, 2000, 5000, 10000):
        c.line([(axis(f), GY), (axis(f), GY + GH)], "14ffffff", 1.0)
    _freq_labels(c, GX, GW, GY + GH + 6, 18, [(20, "20"), (50, "50"), (100, "100"), (200, "200"), (500, "500"),
                                              (1000, "1k"), (2000, "2k"), (5000, "5k"), (10000, "10k"), (20000, "20k")])
    # the legend is drawn per mode (legend_target.png / legend_source.png), in the heading row
    _band_panel(c)
    c.save(path)


COVER_Y = 460                               # Mode Key: the cover over the knob row starts here


def carve_cover(path):
    """CARVE, Mode Key: over the Band row (a Key has no band): a note."""
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    _bg(c)
    x = A.SLOT_X[0]
    c.text("KEY", x, 505, 22, PINK, "SemiBold")
    c.text("The spectrum shows this track's sound, as sent to its Link.", x, 541, 22, INK)
    c.text("Low, High, Amount, Key Follow and the envelope are set on each Target.", x, 575, 20, MUTED)
    c.image().crop((0, COVER_Y, A.PAGE_W, A.PAGE_H)).save(path, optimize=True)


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


LEG_X, LEG_Y, LEG_W, LEG_H = 660, 2, 600, 32   # Source legend in the display's heading row
LEG_RIGHT, LEG_GAP, LEG_SW, LEG_FONT = 1260, 26, 22, 18
HIDDEN = " (hidden)"
# Target legend: one picture per item, right-aligned in the heading row. "main" is always shown; the others are
# layers a tap on the legend hides (2 frames: shown / hidden, following the Hide parameter).
LEGEND_ITEMS = [("main", "After the cut"), ("outside", "Outside the band"), ("cut", "Cut by the key"),
                ("key", "Key")]


def legend_layout():
    """[(key, label, x, w)] of the Target legend items; a toggle's width fits its label + " (hidden)"."""
    f = A.font(LEG_FONT * A.SS, "Regular")
    widths = []
    for key, label in LEGEND_ITEMS:
        text = label if key == "main" else label + HIDDEN
        widths.append(LEG_SW + 8 + int(math.ceil(f.getlength(text) / A.SS)) + 2)
    x = LEG_RIGHT - sum(widths) - LEG_GAP * (len(widths) - 1)
    out = []
    for (key, label), w in zip(LEGEND_ITEMS, widths):
        out.append((key, label, x, w))
        x += w + LEG_GAP
    return out


def _legend_swatch(c, key, alpha=255):
    a = lambda col: A.with_alpha(col, alpha * int(col[:2], 16) // 255)
    if key == "main":
        c.gradient(LIT_B, LIT_A, rect=(0, 8, LEG_SW, 16))
    elif key == "outside":
        c.gradient(a(DIM_B), a(DIM_A), rect=(0, 8, LEG_SW, 16))
    elif key == "cut":
        c.rect((0, 8, LEG_SW, 16), A.with_alpha(CUT, 105 * alpha // 255))
        c.line([(0, 9), (LEG_SW, 9)], a(CUT), 3.0)
    else:   # key: the marker as drawn on the bars
        _key_mark(c, LEG_SW / 2, 16, LEG_SW, alpha)


def legend_item(path, key, label, w):
    """One Target legend item. Toggles: frame 0 shown, frame 1 hidden (faded, "(hidden)" added)."""
    frames = []
    for hidden in ((False,) if key == "main" else (False, True)):
        c = A.Canvas(w, LEG_H)
        _legend_swatch(c, key, 70 if hidden else 255)
        c.text(label + (HIDDEN if hidden else ""), LEG_SW + 8, 6, LEG_FONT, "ff6e6674" if hidden else INK)
        frames.append(c)
    if len(frames) == 1:
        frames[0].save(path)
    else:
        A.film_strip(frames, path)


def legend_source(path):
    """Legend for a Source: only the key line."""
    c = A.Canvas(LEG_W, LEG_H)
    c.gradient(KEY_TOP, KEY_BOT, rect=(0, 8, 22, 16))
    c.line([(0, 9), (22, 9)], KEY_CAP, 2.0)
    c.text("Key: this track's sound, as sent to the Targets", 30, 6, 18, INK)
    c.save(path)


def ruler_source(path):
    """Covers the ruler in Source mode: a Source has no band, it only sends its sound."""
    c = A.Canvas(RW, RH)
    c.rect((0, 0, RW, RH), "ff0b090e")
    c.text("KEY: this track, as sent to its Link", RW / 2, 1, 17, MUTED, "Regular", "ma")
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
                    c.gradient(DIM_B, DIM_A, rect=(3, top, BAR_W - 6, GH - top))
            frames.append(c)
    A.film_strip(frames, path)


def ghost_strip(path):
    """Inside the band, the level BEFORE ducking: a translucent mint column (the key's colour) with a bright cap. The bar (level after ducking) is
    drawn over it, so the mint part left visible is exactly what the key cut away."""
    frames = []
    for i in range(LEVELS):
        c = A.Canvas(BAR_W, GH)
        if i > 0:
            top = level_y(i)
            c.rect((3, top, BAR_W - 6, GH - top), A.with_alpha(CUT, 105))
            c.line([(3, top + 1), (BAR_W - 3, top + 1)], CUT, 3.0, glow=3.0)
        frames.append(c)
    A.film_strip(frames, path)


KEY_BOT, KEY_TOP = "ff3a1d6e", "ffc07aff"   # Source bars: deep violet at the floor up to the key marks' violet
KEY_CAP = "ffeedcff"                        # their bright cap (Target bars: amber to pink)


def key_strip_bands(path):
    """Source: the key's own spectrum as bars, deep violet to violet, with a bright cap: the key's colour, as
    its marks on a Target, and never like a Target's warm bars."""
    frames = []
    for i in range(LEVELS):
        c = A.Canvas(BAR_W, GH)
        if i > 0:
            top = level_y(i)
            c.gradient(KEY_TOP, KEY_BOT, rect=(3, top, BAR_W - 6, GH - top))
            c.line([(3, top + 1), (BAR_W - 3, top + 1)], KEY_CAP, 2.5, glow=3.0, glow_colour=KEY_TOP)
        frames.append(c)
    A.film_strip(frames, path)


KEYMARK = "ffc07aff"                        # Target: the key's level on the bars, bright violet (not the pink of the
                                            # bars, not the mint of the cut)


def _key_mark(c, cx, y, w, alpha=255):
    """A glowing violet cap across the column: the caps of neighbouring bands read as the key's curve."""
    dark = A.with_alpha("ff050407", alpha * 160 // 255)      # a thin dark edge: readable over the warm bars too
    col = A.with_alpha(KEYMARK, alpha)
    x0, x1 = cx - w / 2 + 1, cx + w / 2 - 1
    c.line([(x0, y), (x1, y)], dark, 6.0)
    c.line([(x0, y), (x1, y)], col, 4.0, glow=6.0 if alpha > 200 else 0.0)


def key_mark_strip(path):
    """Target: the key's level in each band, a mark over the bars (frame 0: none)."""
    frames = []
    for i in range(LEVELS):
        c = A.Canvas(BAR_W, GH)
        if i > 0:
            _key_mark(c, BAR_W / 2, level_y(i), BAR_W - 4)
        frames.append(c)
    A.film_strip(frames, path)


# ---- FX page ---------------------------------------------------------------------------------------------------
FX_DISPLAY = (13, 35, 1254, 120)          # the FX page display: row 1 (its knobs are rows 2-4: Effect, Amount, LFO)
FXD = (33, 42, 580, 80)                     # the effect's name and description, left of the sketch
FGX, FGY, FGW, FGH = 180, 128, 400, 14      # the small strength bar (follows FX Glow), its label left of it
FX_FRAMES = 32
# The sketch (right half of the display): the ducked zone between Low and High and the effect's icon on it,
# which shakes while the effect is heard and glows brighter with Mix.
SKX, SKY_, SKW, SKH = 780, 40, 467, 112     # its panel, page coordinates
PX, PY, PW, PH = SKX + 14, SKY_ + 6, SKW - 28, 82    # the plot: 439 x 82; frequency labels under it
Z_TOP, Z_DUCK = 12, PH - 20                 # inside the plot: the level before the cut, the ducked level
ICON_W, ICON_H = 18, 44                     # one slot of the icon strip (shared by all 24 slots)
SLOT_X0 = PX + 3                            # slot k at SLOT_X0 + 18 k: 24 x 18 = 432 px across the plot
ICON_CY = PY + (Z_TOP + Z_DUCK) // 2        # icon centre, page y
ICON_POS = 24                               # icon positions across the plot (must match the plugin)
SHAKE = (0, 1.5, -1.5, 3, -3, 4.5, -4.5, 6.5, -6.5)   # pattern shifts: still, then 4 sizes to the right / left
BRIGHT = (28, 70, 115, 160, 210, 255)       # icon alpha by Mix, 6 steps from 0% to 100%
MASK_FRAMES = 24
FX_COVER_Y = 0
FX_TEXT = {
    "off":   ("OFF", "No effect. Pick Drive, Bloom, Ring or Crush below.",
              "Each one colours the edge of the ducked range while the key ducks it."),
    "drive": ("DRIVE", "The edge grits and thickens on every hit.",
              "It replaces the ducked edge: Character sets how hard, Mix how much."),
    "bloom": ("BLOOM", "What the key cuts away comes back as overtones.",
              "Harmonics folded from the ducked range, added above High."),
    "ring":  ("RING", "The edge rings like a bell on every hit.",
              "Ring modulation at the edge frequency, gliding up on each hit."),
    "crush": ("CRUSH", "The edge breaks into digital grit on every hit.",
              "Fewer bits and a lower sample rate on the ducked edge; Character sets how coarse."),
}


def _fx_glyph(c, kind, cx, cy, alpha=255, k=1.35):
    """The effect's icon, about 60 x 48 (k = 1.35), centred at (cx, cy)."""
    col = A.with_alpha(PINK, alpha)
    lw, gl = 3.2, 1.5 + 3.0 * alpha / 255
    if kind == "drive":
        pts = [(cx + k * (-22 + i * 4.4), cy + k * (10 if i % 2 else -10)) for i in range(11)]
        c.line(pts, col, lw, glow=gl)
    elif kind == "bloom":
        for j, hgt in enumerate((34, 26, 19, 13)):
            hx = cx + k * (-15 + j * 10)
            c.line([(hx, cy + k * 17), (hx, cy + k * (17 - hgt))], col, lw + 0.6, glow=gl)
    elif kind == "ring":
        for d, hgt in ((-6, 30), (6, 30), (-18, 18), (18, 18)):
            c.line([(cx + k * d, cy + k * 16), (cx + k * d, cy + k * (16 - hgt))], col, lw + 0.6, glow=gl)
    elif kind == "crush":
        pts = []
        for i in range(6):
            x0 = cx + k * (-21 + i * 7)
            yy = cy + k * (-11, 5, -5, 11, -8, 4)[i]
            pts += [(x0, yy), (x0 + k * 7, yy)]
        c.line(pts, col, lw, glow=gl)


def _sketch_base(c):
    """The sketch panel, the zone drawn full width and the frequency axis; the masks (Low / High) dim what lies
    outside the band."""
    c.panel((SKX, SKY_, SKW, SKH), radius=10, fill="ff050407", outline="30ffffff")
    for f in (100, 1000, 10000):
        gx = PX + PW * math.log(f / F_LO) / math.log(F_HI / F_LO)
        c.line([(gx, PY), (gx, PY + PH)], "16ffffff", 1.0)
    c.polygon([(PX, PY + Z_TOP), (PX + PW, PY + Z_TOP), (PX + PW, PY + PH), (PX, PY + PH)], fill=A.with_alpha(CUT, 55))
    c.line([(PX, PY + Z_TOP), (PX + PW, PY + Z_TOP)], A.with_alpha(CUT, 150), 1.5)   # before the cut
    c.line([(PX, PY + Z_DUCK), (PX + PW, PY + Z_DUCK)], CUT, 2.5)                    # ducked
    _freq_labels(c, PX, PW, PY + PH + 3, 13, [(20, "20"), (100, "100"), (1000, "1k"), (10000, "10k"), (20000, "20k")])


def sketch_mask(path, low_side):
    """Follows Low (low_side) or High: dims the sketch outside the band and marks the edge."""
    frames = []
    for k in range(MASK_FRAMES):
        x = k / (MASK_FRAMES - 1) * PW
        c = A.Canvas(PW, PH)
        if low_side and x > 0.5:
            c.rect((0, 0, x, PH), "f0050407")
        if not low_side and x < PW - 0.5:
            c.rect((x, 0, PW - x, PH), "f0050407")
        hx = min(max(x, 1.5), PW - 1.5)
        c.line([(hx, Z_TOP - 8), (hx, PH)], CUT, 2.0)
        frames.append(c)
    A.film_strip(frames, path)


def _fx_pattern(c, kind, x0, x1, cy, alpha, phase):
    """The effect's pattern, period 18 px (one slot), from x0 to x1, shifted by `phase` px: tiles seamlessly."""
    col = A.with_alpha(PINK, alpha)
    lw, gl = 3.0, 1.5 + 3.0 * alpha / 255
    P = 18
    start = math.floor((x0 - phase) / P) - 1
    for n in range(start, start + int((x1 - x0) / P) + 3):
        bx = n * P + phase
        if kind == "drive":
            c.line([(bx, cy + 12), (bx + 4.5, cy - 12), (bx + 9, cy + 12), (bx + 13.5, cy - 12), (bx + 18, cy + 12)], col, lw, glow=gl)
        elif kind == "bloom":
            for dx, hgt in ((3, 40), (9, 26), (15, 15)):
                c.line([(bx + dx, cy + 20), (bx + dx, cy + 20 - hgt)], col, lw + 0.6, glow=gl)
        elif kind == "ring":
            for dx, hgt in ((4.5, 36), (13.5, 20)):
                c.line([(bx + dx, cy + 18), (bx + dx, cy + 18 - hgt)], col, lw + 0.6, glow=gl)
        elif kind == "crush":
            pts = []
            for k, yy in enumerate((-12, 6, -4)):
                pts += [(bx + 6 * k, cy + yy), (bx + 6 * k + 6, cy + yy)]
            c.line(pts, col, lw, glow=gl)


def icon_x(k):
    """Page x of slot k (0..ICON_POS-1)."""
    return SLOT_X0 + ICON_W * k


def sketch_icon(path):
    """One slot picture for all 24 slots: frame 0 empty, then per effect (Drive, Bloom, Ring, Crush) x brightness
    (Mix) x shake, as the plugin numbers them. Neighbouring lit slots join into one strip of pattern."""
    frames = [A.Canvas(ICON_W, ICON_H)]
    for kind in ("drive", "bloom", "ring", "crush"):
        for alpha in BRIGHT:
            for dx in SHAKE:
                c = A.Canvas(ICON_W, ICON_H)
                _fx_pattern(c, kind, 0, ICON_W, ICON_H / 2, alpha, dx)
                frames.append(c)
    A.film_strip(frames, path)


def fx_page(path):
    """FX: a display with the chosen effect's description and the glow meter; under it the Effect row (FX, Edge)
    and the Amount row (Drive, Tail, Mix). Each row is one Q-Link group."""
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    _bg(c)
    _display(c, FX_DISPLAY, "Edge FX")
    _sketch_base(c)
    c.text("EFFECT LEVEL", 33, FGY - 2, 14, MUTED, "SemiBold")
    c.panel((FGX - 2, FGY - 2, FGW + 4, FGH + 4), radius=5, fill="ff000000", outline="30ffffff")
    _row_panel(c, A.row_rect(1, 0, 3, pad=ROW_PAD), "Effect")
    _row_panel(c, A.row_rect(2, 0, 2, pad=ROW_PAD), "Amount")
    _row_panel(c, A.row_rect(3, 0, 3, pad=ROW_PAD), "LFO")
    c.save(path)


def fx_desc(path, kind):
    x, y, w, h = FXD
    c = A.Canvas(w, h)
    title, line1, line2 = FX_TEXT[kind]
    c.text(title, 0, 0, 24, PINK if kind != "off" else MUTED, "SemiBold")
    c.text(line1, 0, 32, 19, INK)
    c.text(line2, 0, 58, 15, MUTED)
    c.save(path)


TMX, TMY, TMW, TMH = 615, 42, 140, 46      # the Timing mini graph, right of the description (clear of the sketch)


def fx_timing(path, release):
    """Timing, in the sketch's corner: the cut's envelope (rise, hold, fall) with the part where the effect plays lit:
    the hit (Hit) or the fall (Release)."""
    w, h = TMW, TMH
    c = A.Canvas(w, h)
    c.panel((0, 0, w, h), radius=8, fill="e0050407", outline="40ffffff")
    x0, x1, x2, x3, top, bot = 8, 20, 44, w - 8, 21, h - 6
    def fall(x):
        return top + (bot - top) * (1 - math.exp(-(x - x2) / 18.0))
    env = [(x0, bot), (x1, top), (x2, top)] + [(x, fall(x)) for x in range(x2, x3 + 1, 4)]
    c.line(env, A.with_alpha(CUT, 170), 2.0)
    if release:
        lit = [(x, fall(x)) for x in range(x2, x3 + 1, 4)]
        c.polygon(lit + [(x3, bot), (x2, bot)], fill=A.with_alpha(PINK, 70))
        c.line(lit, PINK, 3.0, glow=2.5)
    else:
        lit = [(x0, bot), (x1, top), (x2, top)]
        c.polygon(lit + [(x2, bot)], fill=A.with_alpha(PINK, 70))
        c.line(lit, PINK, 3.0, glow=2.5)
    c.text("ON RELEASE" if release else "ON HIT", w - 7, 2, 12, INK, "SemiBold", "ra")
    c.save(path)


def fx_swell_badge(path):
    """Shown while Timing is Release: the effect swells as the cut lets go."""
    w, h = 230, 36
    c = A.Canvas(w, h)
    c.panel((1, 1, w - 2, h - 2), radius=17, fill="3aff5c93", outline=PINK, width=1.5)
    c.text("RELEASE SWELL", w / 2, 7, 18, INK, "SemiBold", "ma")
    c.save(path)


def fx_glow_strip(path):
    frames = []
    segs = 32
    sw = FGW / segs
    for k in range(FX_FRAMES):
        lit = int(round(k / (FX_FRAMES - 1) * segs))
        c = A.Canvas(FGW, FGH)
        for s_ in range(segs):
            col = A.mix(LIT_A, PINK, s_ / (segs - 1)) if s_ < lit else "1effffff"
            c.rect((s_ * sw + 1, 3, sw - 2, FGH - 6), col)
        frames.append(c)
    A.film_strip(frames, path)


def fx_cover(path):
    """FX, Mode Key: a Key has no ducked range, so no edge to colour."""
    c = A.Canvas(A.PAGE_W, A.PAGE_H)
    _bg(c)
    _display(c, FX_DISPLAY, "Edge FX")
    x = A.SLOT_X[0]
    c.text("KEY", x + 10, 46, 22, PINK, "SemiBold")
    c.text("Edge FX colours the range a Target ducks.", x + 10, 80, 22, INK)
    c.text("Set it on the Target track; a Key passes its sound through as it is.", x + 10, 114, 18, MUTED)
    c.save(path)


def main():
    os.makedirs(OUT, exist_ok=True)
    for old in ("page_duck.png", "page_dyn.png", "duck_dive.png", "duck_quack.png", "source_panel.png",
                "page_source.png", "source_note.png", "page_spectrum.png", "page_shape.png",
                "shape_cover_l.png", "shape_cover_r.png",
                "carve_cover_l.png", "carve_cover_r.png", "mode_icons.png", "env_threshold.png",
                "fx_icon_hi.png", "fx_icon_lo.png", "fx_icon_mid.png", "fx_swell.png"):
        p = os.path.join(OUT, old)
        if os.path.exists(p):
            os.remove(p)
    page(os.path.join(OUT, "page_main.png"))
    mask_strip(os.path.join(OUT, "low_strip.png"), True)
    mask_strip(os.path.join(OUT, "high_strip.png"), False)
    meter_strip(os.path.join(OUT, "key_strip.png"), KW, KH, KEY_A, KEY_B)
    meter_strip(os.path.join(OUT, "cut_strip.png"), CW, CH, CUT_A, CUT_B)
    status_strip(os.path.join(OUT, "status_strip.png"))
    cat_strips(os.path.join(OUT, "cat_punch.png"), os.path.join(OUT, "cat_groove.png"))
    env_attack_strip(os.path.join(OUT, "env_attack.png"))
    env_release_strip(os.path.join(OUT, "env_release.png"))
    source_cover(os.path.join(OUT, "source_cover.png"))
    spectrum_page(os.path.join(OUT, "page_carve.png"))
    carve_cover(os.path.join(OUT, "carve_cover.png"))
    ruler_strip(os.path.join(OUT, "ruler_low.png"), True)
    ruler_strip(os.path.join(OUT, "ruler_high.png"), False)
    ruler_source(os.path.join(OUT, "ruler_source.png"))
    for key, label, x, w in legend_layout():
        legend_item(os.path.join(OUT, "legend_%s.png" % key), key, label, w)
    legend_source(os.path.join(OUT, "legend_source.png"))
    bar_strip(os.path.join(OUT, "spec_out.png"))
    ghost_strip(os.path.join(OUT, "spec_in.png"))
    key_strip_bands(os.path.join(OUT, "spec_key.png"))
    key_mark_strip(os.path.join(OUT, "spec_keymark.png"))
    fx_page(os.path.join(OUT, "page_fx.png"))
    for kind in FX_TEXT:
        fx_desc(os.path.join(OUT, "fx_%s.png" % kind), kind)
    fx_glow_strip(os.path.join(OUT, "fx_glow.png"))
    fx_timing(os.path.join(OUT, "fx_timing_hit.png"), False)
    fx_timing(os.path.join(OUT, "fx_timing_rel.png"), True)
    sketch_mask(os.path.join(OUT, "fx_mask_lo.png"), True)
    sketch_mask(os.path.join(OUT, "fx_mask_hi.png"), False)
    sketch_icon(os.path.join(OUT, "fx_icon.png"))
    fx_cover(os.path.join(OUT, "fx_cover.png"))
    for name in sorted(os.listdir(OUT)):
        print("  assets/" + name)


if __name__ == "__main__":
    main()
