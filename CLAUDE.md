# Notes for working on Claw Chain

Working notes for whoever (human or Claude) picks this project up next. User-facing docs are in `README.md`; this
file is about how the work is done and what was decided.

## Working rules (from the author)

- **Language:** talk to the author in Russian. Everything written into the repo (README, docs, comments, commit
  messages, release notes, PR texts) is in English.
- **Commit identity:** author and committer `mikhail-eremin <3590390+mikhail-eremin@users.noreply.github.com>`. Never
  invent another `<name>@users.noreply.github.com` address: GitHub links it to a stranger's account (this happened once
  and the whole history had to be rewritten). The same identity goes on commits made through the GitHub API.
- **No SDK changes:** stay within what the MPC Plugin SDK supports as-is (`ui.json`, art, plugin code). Do not patch the
  SDK, its UI generator or system processes, and do not offer to. If something is impossible that way, say so and
  offer only plugin-level workarounds. (The one existing exception is
  `patches/sdk-host-sim-windows-getline.patch`, a compile fix for SDK 1.2's host simulator on Windows that
  `scripts/build.ps1` applies. Do not add more.)
- **Installs are the author's call:** never run `mpc_remote.py add/update/remove/restart` or
  `mpc_local.py install/remove` without an explicit yes for that action on that target. A yes to one install does not
  cover the next build. MPC 3 desktop must be closed before a desktop install.
- **Restarts:** before `mpc_remote.py restart`, ask the author to confirm that the project is saved and that the MPC is
  idle (no Save dialog or progress). A restart once hit the MPC mid-save and wiped a project. If a project is ever
  lost, look in `<project folder>/.MPC_tmp_backups/` first, and copy the backup out before touching anything.
- **Outward steps each need their own yes:** releases, catalog PRs or changes to one, editing release notes, deleting
  releases, renaming the repo, force-pushes. Plain pushes to `main` are routine.
- **Third-party code:** do not download or run code from other repos. That includes the open-mpc catalog's
  `bench.sh`, `catalog_check.py` and `release.py`. Reading them is fine.
- **Content:** no manufacturer names or logos in the plugin name, skin or screenshots. Descriptions (summary,
  `plugin.json`, README) name no other products. "trackspacer" appears only in the README's Keywords line and the
  GitHub repo topics.
- **DSP:** `process()` is realtime-safe (no allocation, locks or IO). Parameter 0 must stay harmless. The effect keeps a
  Knob FX mapping (`knobs` / `shiftKnobs` in `plugin.json`).

## Devices

- **MPC Live III (Gen2):** on the author's network, developer mode on, SSH as root. Ask for its address (it was
  `192.168.0.116`). Run from `sdk/mpcsdk` (the submodule), with global options BEFORE the subcommand:
  ```
  py tools/mpc_remote.py --address <ip> --yes update ../..        # repo root or a zip path
  py tools/mpc_remote.py --address <ip> --yes restart             # only after the checks above
  ```
- **MPC One (Gen1):** no network; the author installs on it by hand from the release zip.

## Everyday commands (Git Bash, from the repo root)

- Build everything + host_sim + link test: `.\scripts\build.ps1` (PowerShell) or `./scripts/build.sh`.
- Quick desktop build: `py sdk/mpcsdk/tools/build.py . --desktop`.
- Host simulator: `sdk/mpcsdk/.sdk-tools/host_sim.exe build/native/claw-chain.dll test --seconds 3 --wav build/test.wav`.
- Link test (two linked instances; must all pass):
  ```
  SDK=sdk/mpcsdk
  "$SDK/.sdk-tools/zigenv/Scripts/python.exe" -m ziglang c++ -std=c++17 -O2 -I"$SDK/framework" \
      -target x86_64-windows-gnu tests/link_test.cpp -o build/link_test.exe
  ./build/link_test.exe build/native/claw-chain.dll
  ```
- PC CPU check (relative numbers only): `tests/cpu_bench.cpp`, built the same way.
- **Art or skin changes:** `py art.py` (needs Pillow), then build, then `py scripts/skin.py`, then build again.
  `skin.py` runs the SDK's `gen_ui.py` unchanged and adds invisible buttons over the MONITOR legend.

## Screenshots

`preview_ui.py` from the SDK draws the real skin. `scripts/preview_spectrum.txt` holds the sample spectrum used for
every published picture (one `Name=value` per line, normalised 0..1):

```bash
mapfile -t S < <(tr -d '\r' < scripts/preview_spectrum.txt)
ARGS=(); for s in "${S[@]}"; do ARGS+=(--set "$s"); done
# MAIN, Target:
py sdk/mpcsdk/tools/preview_ui.py . --no-states --out ../preview "${ARGS[@]}" \
   --set Status=0.3334 --set "Key Level=0.88" --set Reduction=0.5 --set Cat=0.645
# MAIN / MONITOR, Key mode: pass only the "Key N" lines, plus
#   --set Mode=1 --set Status=0.6667 --set "Key Level=0.88" --set Cat=0.6
```

- Pictures go to `docs/screenshots/` at 1280 × 628.
- `catalog-card.png` is the MAIN Target shot pasted at (0, 6) into a 1280 × 640 canvas.
- After a new card, re-pin `screenshot` in `docs/catalog/claw-chain.json` to the commit that holds it.

## Releases and the open-mpc catalog

- Bump `version` in `plugin.json` and `i.version` in `src/ClawChain.cpp` (1.2.0 → `1200`).
- Package with `py sdk/mpcsdk/tools/package.py .`, then copy `dist/claw-chain-X.Y.Z-mpc.zip` to
  `dist/claw-chain-X.Y.Z-mpc-sdk.zip`.
- Release (after the author's yes):
  `gh release create vX.Y.Z dist/claw-chain-X.Y.Z-mpc-sdk.zip -R moo-audio/claw-chain --title "Claw Chain X.Y.Z" --notes-file <notes> --verify-tag`.
  Notes are in English and end with a "Tested" section. Never reuse a tag.
- **No catalog PR is needed for a new version.** The catalog's scheduled build finds GitHub releases by itself and
  converts the SDK zip into Gen1/Gen2 zips.
- **Verified Gen1/Gen2** comes from `tested.json` (repo root). Add a record for the newest stable release per device
  the author tested ("MPC Live III (Gen2)", "MPC One").
- **A catalog PR is needed only to change the entry** (summary, tags, screenshot, `min_os`).
  - Make it from the author's fork of `open-mpc/mpc-vst-plugins` via the GitHub API: sync the fork, create a branch,
    PUT `catalog/plugins/claw-chain.json` with the identity above.
  - PR bodies end with "🤖 Generated with [Claude Code](https://claude.com/claude-code)".
  - History: #1705 initial entry (merged); #1708 summary without other products' names + `min_os` 3.10.1 (merged);
    #1724 screenshot pinned to `a0cf8a4` (open at the time of writing).
- **Plugin Manager thumbnail:**
  - The on-device Plugin Manager bakes card pictures into its skin at its own release. A newly listed plugin shows
    initials ("CC") until the weekly thumbnail pack (SETTINGS → THUMBNAILS → GET → APPLY) or the next Plugin Manager
    release.
  - A changed screenshot reaches devices only with a Plugin Manager release.
- **CPU figure ("run the CPU bench"):**
  - The catalog reads `cpu` from `mpc-plugin.json` inside per-arch zips made by its own `release.py --bench`, after
    `tools/bench.sh -j` on a device. SDK-zip-only releases get `cpu: null`.
  - The author may run it themselves. The reviewed steps: clone the catalog repo, build `bench.c` in Docker
    (`arm64v8/gcc:12-bookworm`), run `tools/bench.sh <arm64 .so> <ip> -j` from Git Bash with an empty project open
    (the bench sweeps Mode/Link and could pair with a real instance), then
    `tools/sdk_release.py <sdk zip> --version X --id claw-chain --repo moo-audio/claw-chain --license MIT -- --bench bench.txt`.
  - Then add the two `-mpc-armv7.zip` / `-mpc-aarch64.zip` files to the release, with the author's yes.
  - Never write a `cpu` figure measured any other way.

## Design decisions worth knowing

- 12 analysis/filter bands (5/6 octave, LR4 crossovers). The residual 2–5 dB at 63 Hz with a lows-free kick is crossover
  overlap with the 112 Hz band, not a bug; documented in README Limitations. `kShapeHalfDb` stays at 9: a
  leak-correction experiment (and 6 dB) barely helped and weakened the near cut, so it was reverted.
- MONITOR cut zone draws the filter bank's real per-band cut (`specCutMax_` → `specCutSnap_`, interpolated on a log
  scale by `modelCut`), not the FFT, which smeared below 100 Hz.
- Key columns and marks fall the picture's 62 dB over Release, clamped to 0.25–0.5 s (`kSpecKeyMinDecay`,
  `kSpecKeyMaxDecay`), so a short kick stays readable.
- Width (FX page) is continuous: the edge band gets a fractional weight (`edgeBands(..., bw)`), ramped per block
  (`fxBw_`). `tests/link_test.cpp` f2 guards against it turning stepwise again.
- Colours (`art.py`): the key is violet everywhere (`KEYMARK`/`KEY_*`, the KEY meter, the LINKED light); CUT and the
  cut zone are mint (`CUT_A`/`CUT_B`, zone `CUT`); Target bars outside the band are dusty rose.
