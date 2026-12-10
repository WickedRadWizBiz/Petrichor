#!/usr/bin/env python3
"""
Scripted checks of a built A/B page (B15). Everything is recomputed from the built page and its clips, never from
the builder's variables.

    python3 Tools/abtest/check_abtest.py [out/petrichor-abtest.html ...] [--sessions 10000] [--shots DIR]
                                         [--skip-browser]

Without arguments it checks out/petrichor-abtest.html and out/petrichor-abtest-lite.html when they exist. Per page:
  1. every pair: both clips decoded from the page's FLAC (inline base64 or the files next to the page), 48 kHz, 2 channels,
     16 bit, equal length (and equal to the manifest), integrated loudness (BS.1770-4, abaudio.py) within 0.1 dB, onset
     (first sample above -40 dB re peak after a 16 Hz high-pass) within 1 ms; FLAC files carry no tags;
  2. a seeded run of N simulated sessions of the page's own randomizer (check_node.js, node) puts the recording first
     50 +- 1 % of the time, every session plays the planned trial multiset;
  3. headless Chromium (check_node.js browser) decodes every stimulus with decodeAudioData (expected length and channel
     count), clicks through a whole session with the keyboard, exports the JSON and lists the network requests;
  4. no leak: file names, the manifest and the script (everything except the visible prose) contain no word starting with
     rec/syn, no baseline/engine/salamander, no gate key names; the visible prose holds no clip id;
  5. page size, full and lite.
Exit status 0 only if every check passes.
"""

import argparse
import base64
import io
import json
import os
import re
import subprocess
import sys

import numpy as np
import soundfile as sf

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import abaudio  # noqa: E402

ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
results = []


def check(name, ok, detail=""):
    results.append(ok)
    print(f"  [{'PASS' if ok else 'FAIL'}] {name}{(': ' + detail) if detail else ''}")
    return ok


def load_page(path):
    html = open(path, encoding="utf8").read()
    manifest = json.loads(re.search(r'<script type="application/json" id="manifest">(.*?)</script>', html, re.S).group(1))
    blobs = {m.group(1): base64.b64decode(m.group(2)) for m in re.finditer(r'<script type="text/plain" id="a-([0-9a-f]+)">(.*?)</script>', html, re.S)}
    base = os.path.dirname(path)
    files = {}
    for s in manifest["stimuli"]:
        if s["id"] in blobs:
            files[s["id"]] = blobs[s["id"]]
        elif s["src"]:
            files[s["id"]] = open(os.path.join(base, s["src"]), "rb").read()
    return html, manifest, files


def check_pairs(manifest, files):
    audio = {}
    ok_fmt = True
    for s in manifest["stimuli"]:
        data = files[s["id"]]
        with sf.SoundFile(io.BytesIO(data)) as f:
            tags = [v for v in f.copy_metadata().values() if v]
            ok_fmt &= (f.samplerate == 48000 and f.channels == 2 and f.subtype == "PCM_16" and f.format == "FLAC"
                       and f.frames == s["n"] and not tags)
        x, _ = sf.read(io.BytesIO(data), dtype="float64", always_2d=True)
        audio[s["id"]] = x
    check("clips are 48 kHz stereo 16-bit FLAC, length = manifest, no tags", ok_fmt, f"{len(audio)} clips")
    max_l = max_o = 0.0
    eq_len = True
    for p in manifest["pairs"]:
        a, b = audio[p["x"]], audio[p["y"]]
        eq_len &= len(a) == len(b)
        max_l = max(max_l, abs(abaudio.loudness_lufs(a) - abaudio.loudness_lufs(b)))
        max_o = max(max_o, abs(abaudio.onset_index(a) - abaudio.onset_index(b)) / 48.0)
    check("pairs have equal length", eq_len, f"{len(manifest['pairs'])} pairs")
    check("loudness difference per pair <= 0.1 dB", max_l <= 0.1, f"max {max_l:.4f} dB")
    check("onset difference per pair <= 1 ms", max_o <= 1.0, f"max {max_o:.3f} ms")
    return audio


def run_node(*args):
    r = subprocess.run(["node", os.path.join(HERE, "check_node.js"), *args], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if r.returncode != 0:
        raise RuntimeError(r.stderr[-2000:])
    return json.loads(r.stdout.strip().splitlines()[-1])


def check_leaks(html, manifest, path):
    names = [os.path.basename(path)] + [os.path.basename(s["src"]) for s in manifest["stimuli"] if s["src"]]
    code = re.search(r"<script>\n(.*)\n</script>", html, re.S).group(1)
    man = re.search(r'<script type="application/json" id="manifest">.*?</script>', html, re.S).group(0)
    forbidden = [r"\brec", r"\bsyn", r"baseline", r"engine", r"salamander", r"\b(A0|C2|F#3|C4|A4|D#5|C6|A7)\b", r"recording_"]
    hits = []
    for label, text in [("file names", "\n".join(names)), ("manifest", man), ("script", code)]:
        for pat in forbidden:
            for m in re.finditer(pat, text, re.I):
                hits.append(f"{label}: {text[max(0, m.start()-15):m.end()+15]!r}")
    check("no leak in file names, manifest or script (rec*, syn*, baseline, engine, salamander, key names)", not hits, "; ".join(hits[:4]))
    prose = re.sub(r"<script.*?</script>|<style.*?</style>", "", html, flags=re.S)
    ids = [s["id"] for s in manifest["stimuli"]]
    check("visible prose names no clip", not any(i in prose for i in ids))
    check("clip ids are random hex, file names carry nothing else",
          all(re.fullmatch(r"[0-9a-f]{10}", i) for i in ids) and all(re.fullmatch(r"[0-9a-f]{10}\.flac", n) for n in names[1:]))


def check_page(path, sessions, shots, skip_browser):
    print(f"\n{path}")
    html, manifest, files = load_page(path)
    audio = check_pairs(manifest, files)
    s = run_node("sim", path, str(sessions))
    rate = s["recFirstRate"]
    check(f"{sessions} simulated sessions: recording first 50 +- 1 %", abs(rate - 0.5) <= 0.01,
          f"{100*rate:.3f} % over {s['samples']} presentations (real {100*s['realRate']:.2f} %, control {100*s['controlRate']:.2f} %; "
          f"per-pair {100*s['perPairMin']:.1f} to {100*s['perPairMax']:.1f} %)")
    check("every simulated session plays the planned trial multiset", s["badTrialMultiset"] == 0, f"{s['trialsPerSession']} trials per session")
    check_leaks(html, manifest, path)
    n_trials = len(manifest["trials"])
    nctl = sum(1 for t in manifest["trials"] if manifest["pairs"][t]["x"] == manifest["pairs"][t]["y"])
    check(">= 40 scored trials in the session (full) / informational (lite)", n_trials >= 40 or "lite" in path, f"{n_trials} trials")
    if not skip_browser:
        b = run_node("browser", path, *(["--shots", shots] if shots else []))
        bad = [d for d in b["decode"] if not d["ok"] or d["length"] != d["expect"] or d["channels"] != 2 or d["rate"] != 48000]
        check("every clip decodes in headless Chromium with expected length and channels", not bad and len(b["decode"]) == len(manifest["stimuli"]),
              f"{len(b['decode'])} decoded ({b['mode']})")
        check("full keyboard session in Chromium ends with results and a JSON export",
              b["session"]["n"] == n_trials and b["export"]["trials"] == n_trials and not b["consoleErrors"],
              f"{b['session']['n']} trials, export {b['export']['name']}, errors {b['consoleErrors'][:2]}")
        external = [u for u in b["requests"] if not (u.startswith("file://") or u.startswith("http://127.0.0.1") or u.startswith("data:") or u.startswith("blob:"))]
        check("no external network requests", not external, f"{len(b['requests'])} requests, e.g. {b['requests'][:2]}")
    size = os.path.getsize(path)
    extra = sum(len(v) for k, v in files.items()) if all(s["src"] for s in manifest["stimuli"]) else 0
    print(f"  size: page {size/1e6:.2f} MB" + (f" + {extra/1e6:.2f} MB of clips = {(size+extra)/1e6:.2f} MB" if extra else ""))
    if "lite" in path:
        check("lite page <= 8 MB", size + extra <= 8e6, f"{(size+extra)/1e6:.2f} MB")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("pages", nargs="*")
    ap.add_argument("--sessions", type=int, default=10000)
    ap.add_argument("--shots")
    ap.add_argument("--skip-browser", action="store_true")
    a = ap.parse_args()
    out = os.path.join(ROOT, "out")
    pages = a.pages or [p for p in (os.path.join(out, "petrichor-abtest.html"), os.path.join(out, "petrichor-abtest-lite.html")) if os.path.exists(p)]
    if not pages:
        sys.exit("no built page found; run Tools/abtest/build_abtest.py first")
    for p in pages:
        check_page(os.path.abspath(p), a.sessions, a.shots, a.skip_browser)
    print(f"\n{sum(results)}/{len(results)} checks passed")
    sys.exit(0 if all(results) else 1)


if __name__ == "__main__":
    main()
