# Claw Chain

**Frequency-range sidechain for Akai MPC, by Moo.** A multiband (12-band) spectral sidechain with a live
spectrum and edge FX:
the kick carves room in the bass only at the frequencies it actually plays, and only inside the range you set.

Put it on two tracks: the key track (kick, vocal…) in **Key** mode, the track that should make room (bass, pad…)
in **Target** mode, same **Link** number. The Target is pushed down inside **Low…High**, the whole range, deepest
where the key's spectrum is loudest: a kick pushes the bass out of its way, a vocal carves its own range out of the
pad. **Amount** is the one strength knob: 20% a touch, 50% clearly, 100% the range gone on every hit. A live spectrum shows what is cut, and a punk cat punches a speaker as hard as it cuts.

- **Sidechain without routing**: the MPC gives insert effects no sidechain input, so two instances talk to each
  other directly (Link 1–8, one Key can feed several Targets).
- **Frequency range control** (Low / High), Amount, Threshold, Attack, Release, Listen Band only.
- **Edge FX** (experimental): Drive, Bloom, Ring or Crush on the edge of the ducked range, as hard as the key ducks it.
- **Gen1 and Gen2**: 32-bit and 64-bit MPCs, MPC 3 desktop, Knob FX on the MPC Sample.
- **Light when idle**: when the track and the key are both silent (transport stopped), the filter banks sleep and a
  Target costs about a tenth of its playing CPU; the first sound wakes it with no delay and no change in the sound.
- **Tested** (v1.2.1): MPC Live III (Gen2) and MPC One (Gen1) standalone, MPC OS 3.11.0; MPC 3 desktop 3.11.0
  on Windows. Details in "Where it was tested" below.

Keywords: sidechain, spectral sidechain, multiband sidechain, frequency-range ducking, dynamic EQ, trackspacer,
kick and bass, make room, mix space.

Built with the official [MPC Plugin SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk) (v1.2).
Runs on standalone MPCs (MPC OS 3.10.1+), in MPC 3 desktop (3.10.2+, desktop plugin testing officially from 3.11),
and as Knob FX on the MPC Sample.

![Target](docs/screenshots/main-target.png)

---

## How it works

Effects on the MPC get only 2 inputs: there is no separate sidechain input. So the plugin works as **a pair of
instances**:

| Track | Mode | What it does |
|---|---|---|
| Kick / vocal (the key) | **Key** | Passes its own sound through unchanged and sends it (mono, at its own level) into a shared "link" 1–8 |
| Bass / pad (the target) | **Target** | Listens to the Key on the same **Link** and pushes down, inside **Low…High**, the frequencies where the key plays |

Both instances live in the same MPC process and exchange audio through shared memory (a lock-free ring buffer, one
writer, many readers). Up to 8 independent pairs (Link 1…8) can run at once, and one Key can duck several Targets
on the same Link.

The Target's signal chain is **spectral**: the cut follows the shape of the key's spectrum.

```
key (from the link) -> 12-band bank -> the key's level in each band
                    -> in each band: depth from Amount (20 % ~4 dB, 50 % ~12 dB, 75 % ~24 dB, 100 % the band is muted)
                       x how far the key is above Threshold (full depth 18 dB above it)
                       x shape (1 where the key is loudest; elsewhere in Low..High at least 1 - Key Follow)
                       x the part of the band inside Low..High
                    -> Attack / Release smooth the cut itself              = this band's cut

own input -> 12-band Linkwitz-Riley bank (phase compensated) -> band x its gain -> sum -> Level
```

The bands are 5/6 octave wide: ~36, 63, 112, 200, 356, 632 Hz, 1.1, 2, 3.6, 6.3, 11 kHz. The cut is deepest where
the key is loudest. How much the rest of Low…High gets is set by **Key Follow** (MONITOR page): at 100 % only the
bands where the key plays are cut (a kick with its lows filtered off leaves the bass's lows alone); at 0 % the whole
range is cut alike, like a plain ducker; in between every band gets at least (100 % − Key Follow) of the deepest
cut. The default is 50 %: the bass also makes room in the harmonics above the kick, but clearly less than where the
kick plays. Measured (a tone in the band, a loud key): Amount 20 % is 4 dB quieter, 50 % 12 dB, 100 % 65 dB, i.e.
silence in the band on every hit. Test: a 50 Hz key cuts the target deeper at 60 Hz than at 3 kHz, a 3 kHz key the
other way round.

The filter bank is a tree of LR4 crossovers with phase compensation on every branch, so the bands sum back to exactly
the input (flat response, only a gentle phase shift): with no cut the Target is transparent, and cutting one band
gives a smooth dip with no bumps next to it. Nothing outside Low…High is cut. Only the bands inside Low…High are
computed, so a narrow range is cheaper.

## Screen

Three pages: **MAIN**, the working page with everything important at hand; **MONITOR**, a large live spectrum with the
band knobs and Listen; **FX**, experimental effects on the edge of the ducked range.

![Target](docs/screenshots/main-target.png)

**MAIN, Target:** the **Setup** column (Mode, **Amount**, Link, Level) and the **Ducking** section: the **Band** strip
(Low…High lit, the part that will be cut) with the **Low** and **High** knobs under it, and the envelope graph (how
fast the cut comes in and lets go) with the **Attack** and **Release** knobs under it; on the right the **Threshold**
knob, the **KEY** and **CUT** meters, the cat and the status. MAIN has every strength and band knob; **Listen**
(Band only) is on MONITOR, next to the spectrum.

The Q-Link groups are the rows of the grid (four knobs, left to right). On MAIN: 1 **Mode, Threshold**; 2 **Amount,
Low, High**; 3 Link; 4 **Level, Attack, Release**.

![Key](docs/screenshots/main-key.png)

**MAIN, Key:** the Target knobs are hidden; Mode and Link stay. The key goes into the Link at its real level, and how
hard it ducks is set by **Threshold** on each Target (one Target can be more sensitive, another gentler). The Key
track's own volume does not change. On the right: a big cat, the **KEY** meter (the key as the Targets hear it) and
the status.

**Level** is on the Target only: its output level. The Key has no Level knob (it used to set the send level into the
Link; in old projects where it was not at 0 dB, move Threshold on the Target by the same amount).

- **KEY**: the key's level in the band (in Key mode, the send level), −60…0 dB, in the key's violet.
- **CUT**: how many dB are cut right now in the most-cut band, 0…48 dB. In mint, like the cut zone on MONITOR: the cut is
  the key at work, not an error; only Link Busy is red.
- **Status**: No Key / Linked / Sending / Link Busy, in the Ducking section's title row.
- **The cat**: a live indicator under the meters, on the right of the Ducking section. On a **Target** it punches a
  speaker as hard as the cut goes: it sits calmly without one (three resting poses in turn: a new one each time the
  cat comes back, and every 4 s while nothing happens), winds up while the cut is under half the depth set by
  **Amount**, and punches when it is over. Hard hits cycle through three poses: a plain punch, a punch with eyes
  shut, and fury with both paws. The motion follows the envelope, so it reflects **Attack** and **Release**. On a hit
  the speaker slides away, the cone flexes and waves fly. On a **Key** the cat nods to the key and the speaker pumps.
  The drawings are in `art-src/cat`; `cat.py` builds the animation from them.

  ![Cat](docs/cat.gif)

KEY, CUT and Status are "live" parameters: the plugin updates them itself 25 times a second, and the pictures on
screen follow them. KEY is the key's real peak in the band (not the detector's envelope): no key, no reading.

### MONITOR page: live spectrum

![Spectrum](docs/screenshots/monitor-target.png)

32 bands from 20 Hz to 20 kHz, 25 updates a second. Small window-to-window jitter is smoothed (a column does not
blink), a real rise shows at once, and when the sound stops a column falls in ~0.1–0.2 s with no false tail. The key
(its columns in Key mode and its marks on a Target) falls slower, over Release, but no faster than 0.25 s and no
slower than 0.5 s, so a short kick is easy to see. The mint cut zone is the filter bank's real cut at each column's frequency (not before minus after from the
FFT, whose short window smears the lows); it is not smoothed: it shows at once at full depth and lets go in ~0.1 s,
so the screen shows as much as is really cut, and where.

A **Target** shows not the key itself but what it does to the track:

- **inside Low…High**: a bright column is the level **after** the cut, and above it a **translucent mint zone** (the
  key's colour) up to the level **before** the cut: the mint is exactly what the key is cutting right now;
- **outside the band**: a muted dusty-rose column, the track **as it is**: you see what plays there, but the plugin
  does not touch it, and the eye stays on the bright Low…High band;
- **key marks**: a glowing violet cap over every column, across the whole spectrum: the key's level in
  that band. Together they read as the key's curve, so you see how it lines up with the cut;
- **the ruler on top**: the Low/High edges of the band;
- **the legend**: tapping an item hides that layer: Outside the band, Cut by the key, Key. A hidden item fades, gets
  "(hidden)" after its name, and the layer leaves the monitor; tap again to bring it back. The main columns (After
  the cut) cannot be hidden. What is hidden is saved with the project;
- **the scale on the left**: level in dB, 0 dB at the top, a line every 12 dB down to −60 dB (2 dB per column step,
  the scale tilted +3 dB/oct);
- the spectrum fills the top three rows at full width; under it one row is the **Band** Q-Link group: Low, High,
  **Key Follow** (how closely the cut follows the key's spectrum) and **Listen** (Band only: hear only the band being
  cut). Threshold, Attack and Release are on MAIN.

A **Key** shows the spectrum of its own sound (the key as it goes into the Link) in violet columns, the colour of the key
marks on a Target, so its screen cannot be mistaken for a Target's warm columns.

![Spectrum, Key](docs/screenshots/monitor-key.png)

How it is done: MPC plugins have no window of their own; the screen is JSON and pictures bound to parameters. 25 times
a second the plugin copies, **at the same moment**, the last 1024 samples (23 ms) of the key, its input and its
output, runs an FFT on each, folds it into 32 bands and writes the result into 96 internal parameters (`Key 1…32`,
`In 1…32`, `Out 1…32`). Every column on screen is a film-strip picture that follows its parameter. The scale is
tilted +3 dB/oct (like most analysers), 32 steps of 2 dB.

The timing is honest: all three pictures are the same moment. After the key stops, the KEY meter is empty in about
100 ms (the FFT window, the band filter ringing out and the screen update interval); the key's columns take their
0.25–0.5 s fall and are then gone, with no tail. `tests/link_test.cpp` checks this.

### FX page: effects on the edge of the cut (experimental)

![FX](docs/screenshots/fx-target.png)

The effect colours the **edge** of Low…High, where the cut ends, and sounds the harder the deeper the key cuts there.
It sounds only from the key: between hits (and with no key at all) it is not there; on a hit it flares up. Target
only.

- **FX**: Off / **Drive** / **Bloom** / **Ring** / **Crush** (a knob; double-tap opens the list):
  - **Drive**: saturation of the edge; on a hit the edge rasps and thickens;
  - **Crush**: the edge crumbles into digital grit: fewer bits (down to ~2) and a lower sample rate (down to 1/30);
  - **Ring**: ring modulation of the edge by a sine at the edge frequency, which rises on a hit (up to 1.6×): a bell-like
    metallic overtone. If the edge is below 150 Hz (the low edge with Both), the tone is taken one or more octaves up,
    from 150 Hz: it stays in tune with the edge but rings instead of just pumping the volume;
  - **Bloom**: the band being cut is folded into overtones and sent above High: the sound gets not only quieter but
    changes colour (the bass leaves room for the kick while its harmonics flare up).
- **Drive, Crush and Ring replace the edge** rather than add to it: the edge stays ducked but sounds different, and the
  cut is not lost (in the test the track's level on hits with and without the effect differs by less than 1.1 dB).
  So with a very deep cut (Amount near 100 %) these effects have almost nothing left to process: the edge is muted.
  **Bloom adds** overtones: it is new sound above the band, with nothing to replace.
- **Character**: the character of the sound, shown in the effect's units: for Drive the gain ("+16 dB"), for Bloom
  the number of harmonics, for Ring how far the overtone moves on a hit ("up to x1.31"), for Crush the bits and the
  rate division ("5.8 bit, 1/8"). **Mix**: how much effect you hear: for Drive, Crush and Ring the dry/wet of the
  edge, for Bloom the overtones' level. **Tail**: 0…2 s, how long the effect holds at the last hit's strength after
  the key lets go, then fades smoothly (120 ms). At 0 the effect fades with the cut. With no key there is never any
  effect, whatever Tail is.
- **Edge**: where it sounds: **Top**, the top edge (at High); **Both**, both edges; **Zone**, all of Low…High. Bloom
  always takes all of Low…High. **Width**: the edge's width: 0 % one band (5/6 octave) at the edge, 100 % the whole
  range from the edge (with Both, each edge up to the middle). The knob shows the width plainly: with Top a range in
  hertz ("356–630 Hz"), with Both the widths of the low and high edges in octaves ("1.7 + 0.8 oct"). Width is
  continuous: the band where its reach ends takes part by the fraction reached, so the effect grows smoothly. Knobs show only when they change
  something: Bloom hides Edge and Width, Edge = Zone hides Width.
- **LFO**: the bottom row (LFO Target, Shape, Rate, Depth) moves **Character**, **Width** or **Mix** around the knob's
  value (±50 % of the scale at Depth 100 %). **Shape**: Sine, Triangle, Saw Up, Saw Down, Square, S&H. **Rate**: one
  knob with a list: free 0.1…20 Hz, and tempo-synced 4 bars…1/32 with triplets (with the transport playing the phase
  comes from the song position, so the LFO sits on the grid). Like the effect, the LFO runs only from the key: while
  the effect sounds (hit and Tail), and it restarts its cycle with each new hit after silence; when the effect is
  quiet the LFO stops and the knobs work as set. You can see it on the diagram: Width stretches the ribbon, Mix
  changes its brightness. LFO Target Off turns it off.
- **Timing**: **Hit**, the effect flares on the hit; **Release** (*Release Swell*), the effect swells as the cut lets
  go: none on the hit, and as the band comes back the edge "breathes out".
- **The diagram**, the right half of the screen, is the main visual:
  - the mint zone is the real Low…High on a 20 Hz…20 kHz axis;
  - a pink ribbon with the effect's pattern lies where it works: at the top edge, at both edges or over the whole
    zone; Width **stretches** it into the range;
  - the pattern **shakes** sideways while the effect works: from 10 % of the effect's strength, wider when stronger
    (4 steps); the strength here ignores Mix;
  - the ribbon's **brightness** is Mix (6 steps: barely visible at 0 %, glowing at 100 %);
  - in the corner, **Timing**: the cut's envelope with the part where the effect plays lit: the hit (ON HIT) or the
    release (ON RELEASE).
- **EFFECT LEVEL**: a small bar under the description: how audible the effect is now.

The effect is full from a 12 dB cut at the edge. Every preset sets FX too: off in the plain ones, set up in Gritty
Bass, Ring Pump and Bloom Bass. Cost: +0.1–0.2 % of a core.

## Parameters

| # | Parameter | Range | Purpose |
|---|---|---|---|
| 0 | Level | −24…+12 dB | Target: the track's output level. Key: no effect and not shown (the track itself is unchanged). Formerly Output |
| 1 | Amount | 0…100 % | Cut strength, the one strength knob: 20 % ~4 dB, 50 % ~12 dB, 75 % ~24 dB, 90 % ~40 dB, 100 % the band is fully muted on a hit. Default 70 % |
| 2 | Unused | — | Formerly Max Cut, hidden. Presets pass their program number through it (FX and Key Follow live outside the preset's parameters, and presets must not touch Mode and Link); after a preset loads the plugin applies its settings and resets this parameter |
| 3 | Threshold | −60…0 dB | The key level where the cut starts; full depth 18 dB above. Default −40 dB |
| 4 | Low | 20 Hz…20 kHz | Bottom of the range where the target can be cut |
| 5 | High | 20 Hz…20 kHz | Top of the range (at least 1/3 octave above Low). Low and High push against each other (no closer than 1/3 octave) |
| 6 | Attack | 0.5…100 ms | How fast it reacts to the key |
| 7 | Release | 10…1000 ms | How fast it recovers |
| 8 | Listen | Full track / Band only | Full track: normal; Band only: hear only what is inside Low…High (with the cut), to set the range |
| 9 | Mode | Target / Key | This instance's role (Key was called Source; projects open as before) |
| 10 | Link | #1…#8 (steps) | The pair number: a Key and Targets with the same number are linked |
| 11 | Live view | Off / On | Not on screen, always On. Whether meters, spectrum and cat update (Off: less load, same sound). Formerly Meters |
| 12–14 | Key Level, Reduction, Status | — | Indicators (read-only) |
| 15–110 | Key 1…32, In 1…32, Out 1…32 | — | The live spectrum (read-only; the plugin writes them) |
| 111 | Cat | 0…31 | The cat (read-only; the plugin writes it) |
| 112 | FX | Off / Drive / Bloom / Ring / Crush | The effect on the edge of the cut (FX page). Default Off |
| 113 | Edge | Top / Both / Zone | Where the effect sounds (Top was called Inner) |
| 114 | Character | 0…100 % | The effect's character (formerly Drive), shown in the effect's units. Default 50 % |
| 115 | Key Follow | 0…100 % | On the MONITOR page. How closely the cut follows the key's spectrum: 100 % only where the key plays, 0 % all of Low…High alike. Default 50 %; every preset sets it |
| 116 | Mix | 0…100 % | How much effect you hear (Drive/Crush/Ring: dry/wet of the edge; Bloom: overtone level). Default 50 % |
| 117 | FX Glow | 0…31 | The effect's strength now (read-only) |
| 118 | Timing | Hit / Release | Hit: the effect on the hit; Release: Release Swell, as the cut lets go |
| 119–121 | Show Outside / Show Cut / Show Key | Shown / Hidden | Monitor layers hidden by tapping the legend (MONITOR). Default Shown |
| 122 | Width | 0…100 % | The edge's width for the effect. Default 0 % (one band) |
| 123–146 | FX Icon 1…24 | — | The FX diagram: a piece of ribbon in each of 24 frequency cells (effect, brightness, shake or empty; read-only) |
| 147–148 | Show Edge / Show Width | Off / On | Whether Edge and Width show on the FX page (read-only; the plugin sets them) |
| 149 | Tail | 0…2000 ms | The effect's tail after a hit: holds this long, then fades in 120 ms. Default 0 |
| 150 | LFO Target | Off / Drive / Width / Mix | What the LFO moves. Default Off |
| 151 | Shape | Sine / Triangle / Saw Up / Saw Down / Square / S&H | LFO shape |
| 152 | Rate | 0.1…20 Hz, 4 bars…1/32 (with triplets) | LFO speed: free or tempo-synced. Default 1/4 |
| 153 | Depth | 0…100 % | LFO depth: 100 % is ±50 % of the scale. Default 50 % |

Presets (they set parameters 0–8, the FX settings and Key Follow; they leave Mode, Link and Live view alone): Kick vs
Bass (default, Amount 70), Make Room, Vocal Space, Snare Pocket, Hat Hole, Full Pump, Gentle Glue without FX; the ones
with FX are in the table below. Key Follow is 50 % in all of them except Vocal Space 75 % (cut only where the voice
is), Hat Hole 70 % (a hole shaped like the hat), Full Pump 0 % (the whole band alike, a plain pump), Gentle Glue 25 %
(even, no dips by frequency) and Ring Pump 30 % (a pump, nearly even).

| Preset | Band, Amount | FX |
|---|---|---|
| Gritty Bass | 20–500 Hz, 65 % | Drive at the top edge, Width 35 %, Character 65 %, Mix 60 %, on the hit, Tail 150 ms |
| Ring Pump | 60–2500 Hz, 60 % | Ring on both edges, Width 30 %, Mix 45 %, Release Swell, Tail 250 ms; the LFO moves Width with a 1/4 triangle (Depth 60 %) |
| Bloom Bass | 20–315 Hz, 85 % | Bloom: the cut bass comes back as overtones, Character 60 %, Mix 55 %, Tail 400 ms |

**MPC Sample (Knob FX):** the knobs are Amount, Low, High; SHIFT + knobs are Threshold, Release, Mode.

## Quick start on the MPC

1. Kick track → Insert FX → External Plugins → **Claw Chain** → Mode: **Key**, Link **#1**.
2. Bass track → the same plugin → Mode: **Target**, Link **#1**. The status should read **LINKED**.
3. The default preset **Kick vs Bass** (Low 20 Hz, High 630 Hz: from the very bottom to the mids, Amount 70 %) makes
   the bass give way to the kick.
4. **Listen: Band only** lets you hear which part of the bass you are cutting. Then set it back to **Full track**.
5. Strength is the **Amount** knob: 20 % barely noticeable, 50 % clear, 100 % the bass in the band is fully muted on a
   hit. If the key is quiet and CUT does not move, lower **Threshold**.

---

## Building

```
git clone --recurse-submodules https://github.com/moo-audio/claw-chain.git
cd claw-chain
```

Windows (PowerShell):

```powershell
.\scripts\build.ps1
```

macOS / Linux:

```
./scripts/build.sh
```

Only Python 3.9+ is needed; the SDK downloads the Zig compiler itself on the first build. The script builds the
plugin for 32/64-bit MPCs and for MPC desktop (Windows x64/ARM64, macOS Intel/Apple Silicon), and runs the SDK's host
simulator and the two-instance link test (`tests/link_test.cpp`).

The result is `build/Moo - VST - Claw Chain/`: copy this folder into `VST2 Plugins`.

The screen art is drawn by `art.py` (needs Pillow: `pip install Pillow`); the PNGs are already in `assets/` and are
not redrawn for a build.

The screen skin is ready-made in `skins/` (the SDK build copies it as is). `scripts/skin.py` makes it: it runs the
SDK's generator (`tools/gen_ui.py`, unchanged) on `ui.json` and puts invisible buttons over the MONITOR legend (the
generator does not make pictures tappable). After changing `ui.json`, `assets/` or the parameters: build once, run
`py scripts/skin.py`, build again.

`patches/sdk-host-sim-windows-getline.patch` is a small fix for SDK 1.2: its host simulator does not compile on
Windows (POSIX `getline`), so the build could not generate the plugin's screen. `build.ps1` applies it itself.

## Testing in MPC 3 Desktop (3.11) without hardware

Since MPC 3.11 the desktop version loads plugins built with this SDK, so everything can be checked on a computer
before moving it to an MPC.

1. Build (see above) and install on this computer:
   ```powershell
   .\scripts\build.ps1 -Install
   ```
   The plugin goes to `Documents\MPC 3\VST2 Plugins\Moo - VST - Claw Chain`.
   (By hand: copy the folder from `build\` there.)
2. If MPC 3 is open: **Tools > Rescan 'External' Plugins**. If it is closed, the plugin appears on the next start.
   The desktop has no External Plugin Support switch; plugins are always visible.
3. Make two tracks: a kick or drum loop on one, a bass or pad on the other.
4. On the first: Insert → **External Plugins → Claw Chain**, Mode **Key**.
   On the second: the same plugin, Mode **Target**, same Link. Status → **LINKED**, CUT shows the cut.
5. Check Listen: Band only, the presets, saving and reopening the project.
6. After a rebuild: on Windows a loaded DLL cannot be replaced, so close the project (or MPC 3), reinstall, then
   remove the plugin from the track and add it again.

What to check in the desktop specifically (nothing else on a computer can check it):
- **whether the KEY / CUT / Status indicators move** during playback. If not, the MPC host does not redraw parameters
  the plugin changes itself; the band and knobs still work, but the indicators stand still;
- **whether the indicators get written into automation** when recording automation. If they do, it is a known
  limitation: the Live view switch is no longer on screen (the cut works as usual).

On MPC hardware: MPC OS 3.10.1+, **Preferences → Enhancements (Beta) → Enable Enhancements** and **External Plugin
Support**; the plugin folder goes into `VST2 Plugins` at the root of the USB/SD drive (or over the network:
`python sdk/tools/mpc_remote.py add .` in developer mode).

## Screenshots

All screen pictures are in `docs/screenshots/` (1280 × 628, about 2:1, like an Open MPC catalog card):
`main-target.png`, `main-key.png`, `monitor-target.png`, `monitor-key.png`, `fx-target.png`. `catalog-card.png` is the
same main page at 1280 × 640 (exactly 2:1) for the catalog card. They are drawn by the SDK's `preview_ui.py` from the
real screen files; the spectrum pictures show sample levels, on the MPC the columns are live.

## Where it was tested

| Version | Where | MPC version | Date |
|---|---|---|---|
| 1.2.1 | MPC Live III (Gen2), standalone | MPC OS 3.11.0 | 2026-12-20 |
| 1.2.1 | MPC One (Gen1), standalone | MPC OS 3.11.0 | 2026-12-20 |
| 1.2.1 | MPC 3 desktop, Windows | 3.11.0 | 2026-12-20 |
| 1.2.0 | MPC Live III (Gen2), standalone | MPC OS 3.11.0 | 2026-12-17 |
| 1.2.0 | MPC One (Gen1), standalone | MPC OS 3.11.0 | 2026-12-17 |
| 1.0.0 | MPC Live III (Gen2), standalone | MPC OS 3.11.0 | 2026-12-16 |
| 1.0.0 | MPC One (Gen1), standalone | MPC OS 3.11.0 | 2026-12-16 |
| 1.0.0 | MPC 3 desktop, Windows | 3.11.0 | 2026-12-16 |

Gen1 was tested on an MPC One, Gen2 on an MPC Live III. Other models of the same generations (Gen1: Live, Live II, X,
Force) load the same build but were not run separately; the MPC Sample was not tested. `tested.json` at the root of
the repo is the same record for the Open MPC catalog (devices only, no desktop).

## Open MPC catalog

The plugin is listed in the [open-mpc/mpc-vst-plugins](https://github.com/open-mpc/mpc-vst-plugins) catalog as an SDK
build: the catalog repackages it for Gen1 (armv7) and Gen2 (aarch64) itself.

- **Release:** a GitHub release `vX.Y.Z` (not a prerelease) with one file, `claw-chain-X.Y.Z-mpc-sdk.zip`: the SDK's
  `tools/package.py` output `dist/claw-chain-X.Y.Z-mpc.zip`, renamed. Inside is the `Moo - VST - Claw Chain/` folder
  with `plugin.json` (`file32` + `file64`), `version.xml` and `Plugin Skins/TUI.json`. Never reuse a tag: the catalog
  converts each zip once.
- **Catalog entry:** `docs/catalog/claw-chain.json`; a copy goes by PR to `catalog/plugins/claw-chain.json`. Its
  picture points at `catalog-card.png` by commit, not by branch (catalog rules: a tag or a commit). A PR is needed
  only to change the entry (summary, tags, screenshot); new releases are picked up by the catalog's scheduled job.
- **Verified Gen2:** computed by the catalog every night: the newest stable release has a record in `tested.json` (at
  the repo root) with a device whose name contains "Gen2" (Live III); a record with any other device (e.g. MPC One)
  gives **Verified Gen1**.
- **New version:** bump `version` in `plugin.json` (and `i.version` in the code), test on a device, add a record to
  `tested.json`, publish a release with a new tag.

## Limitations (honestly)

- **The name in the MPC mixer**: the MPC truncates long names of external plugins ("Claw Sidechain" showed as
  "Claw .echain"), and there is no separate short name for the Insert slot (`shortName` works only on the MPC
  Sample). So the name is short: "Claw Chain" fits whole.
- **Up to one block of key latency** (128 samples by default ≈ 3 ms): tracks are processed in turn, and if a Target
  runs before its Key it sees the previous block's key. Inaudible with Attack ≥ 1 ms.
- One Key per Link. A second Key on the same Link shows **Link Busy** and does not send.
- If the Key is deleted or bypassed, the Target stops ducking after ~0.25 s and shows **No Key**.
- 12 bands of 5/6 octave: the key's shape is followed at that resolution; neighbouring bands overlap, so a pure tone
  also cuts its neighbours a little. Even at Key Follow 100 % a kick with no lows dips the bass's 63 Hz by a few dB
  when the 112 Hz band is cut hard (the crossover slopes share that region); below 45 Hz it stays under ~2 dB.
- The on-screen indicators are quantised: the band has 64 positions over 3 decades, the meters 25 steps, the spectrum
  32 bands × 32 steps.
- The lowest spectrum bands (below ~200 Hz) are approximate: the short window (1024 points, for timing accuracy) gives
  43 Hz bins, already 1/3 octave at 130 Hz; bands narrower than a bin are interpolated between neighbouring bins.
- The 96 internal spectrum parameters are visible in the MPC's automation lists; there is no point touching them, the
  plugin overwrites them at once. Indicator updates (the Live view parameter) are always on; there is no switch on
  screen.
- CPU: the filter bank is clearly heavier than a single band. A Target on the desktop: ~0.9 % of a core with Low…High
  20–630 Hz, ~1.5 % over the full range (plus the key analysis while a Key is linked); a narrow Low…High is cheaper. On
  an MPC (ARM) it is several times more: on an MPC One one playing Target took about 10 % of the CPU meter. In silence
  (track and key quiet for 0.25 s, cut and effect faded) the filter banks sleep: a desktop Target ~0.1 % instead of
  ~1.1 %. Narrow Low…High and watch the CPU meter with your instances.

## License

MIT (see `LICENSE`). Built on the MPC Plugin SDK (MIT, © inMusic Brands). No Steinberg VST SDK code is used. The DSP
(RBJ biquads, Linkwitz-Riley) comes from the SDK's `framework/dsp` and well-known formulas.
