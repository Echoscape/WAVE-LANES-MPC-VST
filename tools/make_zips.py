#!/usr/bin/env python3
"""Splits the finished build (release.sh) into one zip per MPC generation, in dist/."""
import json
import os
import zipfile

P = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
N = "ECHOSCAPE - VST - Wave Lanes"
B, OUT = os.path.join(P, "build", N), os.path.join(P, "dist")
V = json.load(open(os.path.join(P, "plugin.json")))["version"]
GEN = {"Gen1-arm32": ("arm32", "file64", "MPC X, X SE, Live, Live II, One, One+, Key 61, Key 37 and Force"),
       "Gen2-arm64": ("arm64", "file32", "MPC Live III, XL, One Gen 2 and Key 37 Gen 2")}
HOW = """WAVE LANES {v} by ECHOSCAPE - {g} build
For: {who}
Needs: MPC OS 3.10.1 or later

INSTALL
1. On the MPC: Preferences > Enhancements. Turn on Enable Enhancements and External Plugin Support.
2. On a USB drive or SD card, make a folder named exactly: VST2 Plugins
3. Copy the whole folder "{n}" into it. If an older Wave Lanes is there, replace it.
   Move your own Wavestation banks and waves out of the old folder first.
4. Put the drive in the MPC and restart it. Wave Lanes is listed under External Plugins.

PAD CORNERS (MPC Live III and XL, the MPCs with MPCe pads)
Press PADS on the first page, or open the PADS page (F6). MPE must also be on for the track.
Each corner of every pad then plays one of the four layers: A top left, B top right, C low right, D low left.
HIT keeps the corner you struck. SLIDE blends the layers as your finger moves.
Drag a letter to put another layer in that corner. On other MPCs leave PADS off: nothing else changes.

MATRIX (F5)
Six cables. Double-tap the left socket to pick a source and the right socket to pick a target, then drag the
cable: right for more, left for less or for the opposite direction. Press F5 again for the same slots as knobs.
"""


def main():
    os.makedirs(OUT, exist_ok=True)
    for g, (arch, drop, who) in GEN.items():
        path = os.path.join(OUT, "Wave-Lanes-%s-MPC-%s.zip" % (V, g))
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
            for root, dirs, files in os.walk(B):
                dirs.sort()
                for f in sorted(files):
                    full = os.path.join(root, f)
                    rel = os.path.join(N, os.path.relpath(full, B))
                    if f.endswith(".so") and arch not in f:
                        continue
                    if rel == os.path.join(N, "plugin.json"):
                        j = json.load(open(full))
                        j.pop(drop, None)
                        z.writestr(rel, json.dumps(j, indent=2))
                        continue
                    z.write(full, rel)
            z.writestr("INSTALL.txt", HOW.format(v=V, g=g.split("-")[0], who=who, n=N))
        print("%s  %.1f MB" % (os.path.basename(path), os.path.getsize(path) / 1e6))


if __name__ == "__main__":
    main()
