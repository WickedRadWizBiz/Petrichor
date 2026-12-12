#!/usr/bin/env python3
"""
B14 check: the WebAssembly engine against the native one, and the sizes.

    python3 Tools/web/check_wasm.py [--render build-engine/PetrichorRender] [--wasm out/petrichor.wasm]
                                    [--html out/petrichor-web.html] [--keep dir]

Renders 4 notes (keys 21, 60, 84, 108, velocity 80, 3 s, Piano I) with `PetrichorRender --note` and with
Tools/web/render_note.mjs (same bare settings, 48 kHz), plus a short passage with a pedal (`--events`), and
requires the null of the Wasm render against the native one <= -60 dB. Reports the engine blob (<= 4 MB) and the
page size (when --html is given or the page can be built from frontend/dist). Builds the .wasm when --wasm is absent.
The Wasm engine is also rendered in blocks of 128, 37 and 1 (default weather, a pedalled passage with a sustained chord)
and required to null at <= -90 dB against the 128 render. Exit code 0 when every check passes.
"""
import argparse
import math
import os
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
NULL_LIMIT_DB = -60.0
INVARIANCE_LIMIT_DB = -90.0
BLOB_LIMIT = 4_000_000


def read_wav24(path):
    data = open(path, "rb").read()
    assert data[:4] == b"RIFF" and data[36:40] == b"data"
    n = struct.unpack("<I", data[40:44])[0] // 3
    out = []
    for i in range(n):
        v = int.from_bytes(data[44 + 3 * i:47 + 3 * i], "little", signed=False)
        out.append((v - (1 << 24) if v & 0x800000 else v) / 8388607.0)
    return out


def null_db(a, b):
    num = sum((x - y) ** 2 for x, y in zip(a, b))
    den = sum(x * x for x in a)
    return 10.0 * math.log10(max(num, 1e-30) / max(den, 1e-30))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--render", default=os.path.join(ROOT, "build-engine", "PetrichorRender"))
    ap.add_argument("--wasm")
    ap.add_argument("--html")
    ap.add_argument("--keep", help="keep the renders in this directory")
    args = ap.parse_args()

    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        work = args.keep or tmp
        os.makedirs(work, exist_ok=True)
        wasm = args.wasm or os.path.join(work, "petrichor.wasm")
        if not args.wasm:
            subprocess.run([sys.executable, os.path.join(ROOT, "Tools", "web", "build_web.py"), "--wasm-out", wasm], check=True)
        size = os.path.getsize(wasm)
        ok = size <= BLOB_LIMIT
        failures += not ok
        print(f"engine .wasm: {size / 1e6:.2f} MB (limit {BLOB_LIMIT / 1e6:.0f} MB) {'ok' if ok else 'FAIL'}")

        html = args.html
        dist = os.path.join(ROOT, "frontend", "dist", "index.html")
        if not html and os.path.exists(dist):
            html = os.path.join(work, "petrichor-web.html")
            subprocess.run([sys.executable, os.path.join(ROOT, "Tools", "web", "build_web.py"), html], check=True,
                           stdout=subprocess.DEVNULL)
        if html and os.path.exists(html):
            print(f"page: {os.path.getsize(html) / 1e6:.2f} MB ({html})")
        else:
            print("page: not built (frontend/dist/index.html is missing)")

        render_note = os.path.join(ROOT, "Tools", "web", "render_note.mjs")
        cases = []
        for key in (21, 60, 84, 108):
            for settled in (0, 1):
                cases.append((f"key {key} V80 3 s settled={settled}", ["--note", str(key), "80", "3"], settled))
        events = os.path.join(work, "passage.txt")
        with open(events, "w") as f:
            f.write("# a chord with the pedal, then a line\npedal 0.0 1\n0.0 48 70 1.0\n0.05 55 64 1.0\n0.10 64 60 1.0\n"
                    "pedal 1.5 0\n1.6 72 90 0.4\n2.0 79 40 0.3\n")
        for character in (0, 1):
            cases.append((f"passage with pedal, character {character}", ["--events", events], character))

        for label, spec, extra in cases:
            tag = label.replace(" ", "_").replace("=", "")
            nat, web = os.path.join(work, tag + "_native.wav"), os.path.join(work, tag + "_wasm.wav")
            if spec[0] == "--note":
                subprocess.run([args.render, *spec, nat, "0", "0", "0.7", str(extra), "0"], check=True)
                subprocess.run(["node", render_note, wasm, *spec, web, "0", "0", "0.7", str(extra), "0"], check=True)
            else:
                subprocess.run([args.render, "--events", events, "3", nat, str(extra)], check=True)
                subprocess.run(["node", render_note, wasm, "--events", events, "3", web, str(extra)], check=True)
            db = null_db(read_wav24(nat), read_wav24(web))
            ok = db <= NULL_LIMIT_DB
            failures += not ok
            print(f"  {label:42s} null {db:7.1f} dB (limit {NULL_LIMIT_DB:.0f}) {'ok' if ok else 'FAIL'}")

        # Block-size invariance of the Wasm engine (AGENTS.md section 2; `PetrichorTests host` natively): one scene, the
        # default weather, Piano I, rendered in blocks of 128 (the worklet's) and in odd ones; null <= -90 dB against 128.
        scene = os.path.join(work, "scene.txt")
        with open(scene, "w") as f:
            f.write("pedal 0.0 1\n0.0 36 90 6\n0.0 48 80 6\n0.05 55 70 6\n0.1 64 75 6\n0.15 72 70 6\n0.2 79 65 6\n"
                    "pedal 3.0 0\n3.1 60 80 2\n3.5 67 70 2\n4.0 76 60 2\npedal 4.5 1\n5.0 40 100 1\n")
        ref = os.path.join(work, "scene_128.wav")
        subprocess.run(["node", render_note, wasm, "--events", scene, "7", ref, "0", "--block", "128", "--weather"], check=True)
        refdata = read_wav24(ref)
        for block in (37, 1):
            out = os.path.join(work, f"scene_{block}.wav")
            subprocess.run(["node", render_note, wasm, "--events", scene, "7", out, "0", "--block", str(block), "--weather"], check=True)
            db = null_db(refdata, read_wav24(out))
            ok = db <= INVARIANCE_LIMIT_DB
            failures += not ok
            print(f"  block {block:3d} against 128, default weather      null {db:7.1f} dB (limit {INVARIANCE_LIMIT_DB:.0f}) {'ok' if ok else 'FAIL'}")
    print(f"{failures} failures")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
