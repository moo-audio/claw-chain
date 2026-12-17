"""skin.py - make skins/ (the plugin's touch UI) from ui.json, plus what ui.json cannot say.

    py scripts/skin.py            after changing ui.json, assets/ or the parameters (needs build/params.json:
                                  run a build once first); then build as usual

The SDK's generator (tools/gen_ui.py, run unchanged) turns ui.json into TUI.json + Q-Links.json. Its pictures take
no touches, so the MONITOR legend could not be tapped. This script runs the generator into skins/ and lays an
invisible toggle over each legend item that hides a layer ("Show Outside", "Show Cut", "Show Key"): a tap flips
the parameter, the item's picture shows "(hidden)" and the plugin stops publishing that layer. When skins/ exists
the SDK's build.py copies it as it is (the hand-written skins route, docs/ui-guide.md "Regenerating").
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOGGLES = {"legend_outside.png": "Show Outside", "legend_cut.png": "Show Cut", "legend_key.png": "Show Key"}
TAP_Y, TAP_H, TAP_PAD = 0, 48, 6     # the heading row and a little over the ruler (a picture: it takes no touches); 48 px for a finger


def find_sdk():
    for c in (os.environ.get("MPC_SDK"), os.path.join(ROOT, "sdk"), os.path.join(ROOT, "..", "sdk", "mpcsdk")):
        if c and os.path.isfile(os.path.join(c, "tools", "gen_ui.py")):
            return os.path.abspath(c)
    sys.exit("skin.py: MPC Plugin SDK not found (set MPC_SDK)")


def main():
    sdk = find_sdk()
    params_json = os.path.join(ROOT, "build", "params.json")
    if not os.path.isfile(params_json):
        sys.exit("skin.py: build/params.json is missing: build once first")
    params = json.load(open(params_json, encoding="utf-8"))
    plist = params["params"] if isinstance(params, dict) else params
    index = {p["name"]: p.get("index", i) for i, p in enumerate(plist)}

    tmp = tempfile.mkdtemp(prefix="skin-")
    try:
        out = os.path.join(tmp, "skins")
        subprocess.check_call([sys.executable, os.path.join(sdk, "tools", "gen_ui.py"), "--params", params_json,
                               "--ui", os.path.join(ROOT, "ui.json"), "--out", out,
                               "--kit-cache", os.path.join(ROOT, "build"),
                               "--assets-dir", os.path.join(ROOT, "assets"), "--quiet"])
        tui_path = os.path.join(out, "TUI.json")
        tui = json.load(open(tui_path, encoding="utf-8"))
        tab = next(t for t in tui["pageData"]["tabs"] if t["tabName"] == "MONITOR")
        children = tab["componentDefinition"]["componentsData"]
        added = 0
        for e in list(children):
            image = e["componentData"]["data"].get("image") if e["componentData"]["type"] == "Image" else None
            if image not in TOGGLES:
                continue
            x, _, w, _ = (float(v) for v in e["bounds"]["bounds"].split())
            handle = "Parameter %d" % index[TOGGLES[image]]
            bounds = dict(e["bounds"])
            bounds.update({"acceptsHWFocus": "No", "showWhenDataModelInvalid": "Hide",
                           "bounds": "%g %g %g %g" % (x - TAP_PAD, TAP_Y, w + 2 * TAP_PAD, TAP_H)})
            children.append({
                "version": 2,
                "componentData": {"version": 1, "name": image[:-4] + " tap", "type": "Button",
                                  "data": {"version": 2, "onImage": "hit_area.png", "offImage": "hit_area.png",
                                           "buttonId": 1, "numButtonsInGroup": 1, "handleName": "Data",
                                           "gestureBehaviour": "Instant"}},
                "handle remapping": {"version": 1, "map": [{"key": "Data", "value": handle}]},
                "bounds": bounds,
            })
            added += 1
        if added != len(TOGGLES):
            sys.exit("skin.py: found %d of the %d legend toggles in the MONITOR tab" % (added, len(TOGGLES)))
        if not os.path.isfile(os.path.join(out, "hit_area.png")):
            shutil.copy(os.path.join(sdk, "ui-kit", "mpc-red", "hit_area.png"), out)
        with open(tui_path, "w", encoding="utf-8", newline="\n") as f:
            json.dump(tui, f, indent=4, ensure_ascii=False)
            f.write("\n")
        dest = os.path.join(ROOT, "skins")
        if os.path.isdir(dest):
            shutil.rmtree(dest)
        shutil.copytree(out, dest)
        print("skin.py: skins/ written, %d legend toggles on MONITOR" % added)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
