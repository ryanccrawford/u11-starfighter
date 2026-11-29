#!/usr/bin/env python3
"""Bake a voice line's mouth track for the in-engine lip-sync player (TalkingCharacter).

Runs Rhubarb Lip Sync (MIT, https://github.com/DanielSWolf/rhubarb-lip-sync) on a WAV/OGG and maps its
mouth shapes (A-H, X) onto the 15 MPFB / Meta viseme shape keys of the character GLB:

    A->PP  B->DD/kk/SS  C->E  D->aa  E->O  F->U  G->FF  H->nn  X->sil

Usage:
    python3 tools/bake_visemes.py --rhubarb /path/to/rhubarb assets/voice/line.ogg [--dialog line.txt]
    python3 tools/bake_visemes.py --cues rhubarb.json assets/voice/line.ogg      # reuse a Rhubarb JSON
Writes assets/voice/<line>.visemes.json next to the audio (text asset, committed to git).
Also bakes a loudness envelope ("env", 0..1 at --env-rate Hz, needs ffmpeg) so loud syllables open wider
and pauses close the mouth at runtime. Pass --dialog with the line's script: Rhubarb then recognises the
words from the text instead of guessing, which places the shapes noticeably better.
"""
import argparse, array, json, math, os, subprocess, sys

VISEMES = ["viseme_sil", "viseme_PP", "viseme_FF", "viseme_TH", "viseme_DD", "viseme_kk", "viseme_CH",
           "viseme_SS", "viseme_nn", "viseme_RR", "viseme_aa", "viseme_E", "viseme_I", "viseme_O", "viseme_U"]
SHAPES = {   # Rhubarb mouth shape -> viseme weights
    "A": {"viseme_PP": 1.0},
    "B": {"viseme_DD": 0.45, "viseme_kk": 0.25, "viseme_SS": 0.55, "viseme_I": 0.15},
    "C": {"viseme_E": 0.85, "viseme_aa": 0.2},
    "D": {"viseme_aa": 1.0},
    "E": {"viseme_O": 0.9, "viseme_aa": 0.15},
    "F": {"viseme_U": 0.9},
    "G": {"viseme_FF": 1.0},
    "H": {"viseme_nn": 0.9},
    "X": {"viseme_sil": 1.0},
}

def envelope(audio, rate, ffmpeg="ffmpeg"):
    """RMS loudness per 1/rate s (20 ms windows), in dB mapped to 0..1 between the noise floor and loud speech."""
    sr = 16000
    raw = subprocess.check_output([ffmpeg, "-v", "error", "-i", audio, "-ac", "1", "-ar", str(sr), "-f", "f32le", "-"])
    x = array.array("f"); x.frombytes(raw)
    hop, win = sr // rate, sr // 50
    db = []
    for i in range(0, max(1, len(x) - win), hop):
        seg = x[i:i + win]
        db.append(10 * math.log10(sum(v * v for v in seg) / len(seg) + 1e-10))
    srt = sorted(db)
    hi = srt[int(len(srt) * 0.97)]          # loud speech
    lo = max(srt[int(len(srt) * 0.10)], hi - 42)   # noise floor / pauses
    return [round(min(1.0, max(0.0, (d - lo) / max(1e-3, hi - lo))) ** 1.3, 3) for d in db]

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("audio")
    ap.add_argument("--rhubarb", help="rhubarb executable (runs it)")
    ap.add_argument("--cues", help="existing Rhubarb JSON output instead of running rhubarb")
    ap.add_argument("--dialog", help="transcript text file (improves recognition)")
    ap.add_argument("--blend", type=float, default=0.06, help="cross-fade seconds between mouth shapes")
    ap.add_argument("--env-rate", type=int, default=100, help="loudness envelope samples per second (0 = none)")
    ap.add_argument("--ffmpeg", default="ffmpeg")
    ap.add_argument("-o", "--out")
    a = ap.parse_args()
    if a.cues:
        cues = json.load(open(a.cues))
    else:
        if not a.rhubarb: sys.exit("need --rhubarb or --cues")
        cmd = [a.rhubarb, "-q", "-f", "json", "--extendedShapes", "GHX", a.audio]
        if a.dialog: cmd[1:1] = ["-d", a.dialog]
        cues = json.loads(subprocess.check_output(cmd))
    keys = []
    for c in cues["mouthCues"]:
        w = SHAPES.get(c["value"], SHAPES["X"])
        keys.append({"t": round(float(c["start"]), 3), "cue": c["value"], "w": [round(w.get(v, 0.0), 3) for v in VISEMES]})
    base = os.path.splitext(a.audio)[0]
    out = a.out or base + ".visemes.json"
    rel = os.path.basename(a.audio)
    doc = {"version": 1, "audio": rel, "duration": round(float(cues["metadata"]["duration"]), 3),
           "source": "Rhubarb Lip Sync 1.14.0 (MIT), tools/bake_visemes.py", "blend": a.blend,
           "visemes": VISEMES, "keys": keys}
    env = envelope(a.audio, a.env_rate, a.ffmpeg) if a.env_rate > 0 else []
    if a.dialog: doc["source"] += ", with dialog text"
    with open(out, "w") as f:
        f.write("{\n")
        for k in ("version", "audio", "duration", "source", "blend", "visemes"):
            f.write(f'  "{k}": {json.dumps(doc[k])},\n')
        f.write('  "keys": [\n' + ",\n".join("    " + json.dumps(k) for k in keys) + "\n  ]")
        if env:
            f.write(',\n  "envRate": %d,\n  "env": [\n' % a.env_rate)
            f.write(",\n".join("    " + ", ".join(str(v) for v in env[i:i + 25]) for i in range(0, len(env), 25)) + "\n  ]")
        f.write("\n}\n")
    print(f"{out}: {len(keys)} keys, {doc['duration']} s")

if __name__ == "__main__":
    main()
