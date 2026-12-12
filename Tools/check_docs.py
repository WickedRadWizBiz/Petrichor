#!/usr/bin/env python3
"""
Keeps the documentation honest (B16). Stdlib only; one PASS / FAIL line per check; exit 0 only if every check passes.

    python3 Tools/check_docs.py

  a. stale terms: words of the retired Piano I model (the two-mode-per-partial analysis with recorded attack
     residuals, `PianoHybrid`, piano_hybrid.bin) and of the retired thunder (a roll that made sound) must not appear
     in README.md, AGENTS.md, frontend/src/, Source/ or Tools/ (research/, plans/, task_state.md, routing_stats.md,
     build*/, out/ and node_modules/ are history and are not scanned). ALLOWLIST lists the places that say a thing was
     retired; each entry has its reason.
  b. frontend/src/params.js equals Source/Plugin/Parameters.h: id, name, unit, min, max, default and skew centre of
     all 27 parameters, in order.
  c. the CC-BY 3.0 credit to Alexander Holm (Salamander Grand Piano V3) is in README.md and in the blob's META section
     (read with Tools/hybrid/resynth/blob.py's reader).
  d. README.md's parameter table has every parameter id, once, and the same count as Parameters.h.
  e. every Source/, Tools/, Tests/, docs/ and frontend/ path the README and AGENTS.md name in backticks exists.
  f. every scanned .md has an even number of ``` fence lines (an unclosed code block swallows what follows).
"""

import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

SCAN = ["README.md", "AGENTS.md", "docs", "frontend/src", "Source", "Tools"]
SKIP_DIRS = {"research", "plans", "node_modules", "out", "dist", ".git", "__pycache__", "renders", "fixtures"}
TEXT_EXT = {".md", ".py", ".js", ".jsx", ".ts", ".tsx", ".cpp", ".h", ".hpp", ".mjs", ".sh", ".txt", ".css", ".html",
            ".json", ".cmake"}

# (regex, label). Case-insensitive.
STALE = [
    (r"PianoHybrid", "PianoHybrid"),
    (r"piano_hybrid", "piano_hybrid"),
    (r"attack residual", "attack residual"),
    (r"two-mode", "two-mode"),
    (r"\bmu-law\b|μ-law|\bmu law\b", "mu-law"),
    (r"kMeasuredTrimDb", "kMeasuredTrimDb"),
    (r"thunder roll(?![\w-])", "thunder roll"),
    (r"\bthe roll(?![\w-])", "the roll"),
    (r"250 ?ms[^.\n]{0,80}(residual|hammer, action|attack noise)|(residual|attack noise)[^.\n]{0,80}250 ?ms",
     "250 ms (the old residual)"),
    (r"\b2 modes per partial\b", "2 modes per partial"),
    (r"measured attack\b|attack noise", "measured attack / attack noise"),
    (r"analyse_salamander\.py[^\n]{0,60}\.bin", "analyse_salamander.py writing a blob"),
    (r"\b66 checks\b|\b17 tests\b", "a hard-coded test count"),
]

# (path relative to the root, label): each says a retired thing was retired, or is the check's own list.
ALLOWLIST = {
    ("Tools/check_docs.py", None): "this script lists the stale terms",
    ("Tools/hybrid/analyse_salamander.py", "two-mode"): "its docstring says the two-mode analysis is retired",
    ("Tools/hybrid/analyse_salamander.py", "attack residual"): "its docstring says the recorded attack residuals are retired",
}

fails = 0


def report(ok, name, detail=""):
    global fails
    if not ok:
        fails += 1
    print(f"{'PASS' if ok else 'FAIL'}  {name}" + (f": {detail}" if detail else ""))


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


def files():
    for entry in SCAN:
        p = os.path.join(ROOT, entry)
        if os.path.isfile(p):
            yield entry
            continue
        for d, dirs, names in os.walk(p):
            dirs[:] = sorted(x for x in dirs if x not in SKIP_DIRS and not x.startswith("build"))
            for n in sorted(names):
                if os.path.splitext(n)[1] in TEXT_EXT:
                    yield os.path.relpath(os.path.join(d, n), ROOT).replace(os.sep, "/")


def check_stale():
    hits, allowed = [], 0
    scanned = 0
    for rel in files():
        try:
            text = read(rel)
        except (UnicodeDecodeError, OSError):
            continue
        scanned += 1
        for pat, label in STALE:
            for m in re.finditer(pat, text, re.IGNORECASE):
                if (rel, label) in ALLOWLIST or (rel, None) in ALLOWLIST:
                    allowed += 1
                    continue
                line = text.count("\n", 0, m.start()) + 1
                hits.append(f"{rel}:{line} [{label}]")
    report(not hits, "a. no stale terms", f"{scanned} files scanned, {allowed} allow-listed"
           if not hits else "; ".join(hits[:12]) + (f"; and {len(hits) - 12} more" if len(hits) > 12 else ""))


def parse_cpp_params():
    text = read("Source/Plugin/Parameters.h")
    num = r"(-?[\d.]+)f"
    rows = re.findall(r'\{\s*"(\w+)",\s*"([^"]+)",\s*"([^"]*)",\s*' + num + r",\s*" + num + r",\s*" + num + r",\s*" + num,
                      text)
    return [(i, n, u, float(lo), float(hi), float(d), float(c)) for i, n, u, lo, hi, d, c in rows]


def parse_js_params():
    text = read("frontend/src/params.js")
    num = r"(-?[\d.]+)"
    rows = re.findall(r'\{\s*id:\s*"(\w+)",\s*name:\s*"([^"]+)",.*?unit:\s*"([^"]*)",\s*min:\s*' + num + r",\s*max:\s*" + num
                      + r",\s*def:\s*" + num + r",\s*centre:\s*" + num, text, re.DOTALL)
    return [(i, n, u, float(lo), float(hi), float(d), float(c)) for i, n, u, lo, hi, d, c in rows]


def check_params():
    cpp, js = parse_cpp_params(), parse_js_params()
    bad = []
    if len(cpp) != 27 or len(js) != 27:
        bad.append(f"expected 27 parameters, Parameters.h has {len(cpp)}, params.js has {len(js)}")
    for a, b in zip(cpp, js):
        for field, x, y in zip(("id", "name", "unit", "min", "max", "default", "centre"), a, b):
            if x != y:
                bad.append(f"{a[0]}: {field} {x!r} (Parameters.h) vs {y!r} (params.js)")
    if [r[0] for r in cpp] != [r[0] for r in js]:
        bad.append("the order of the ids differs")
    report(not bad, "b. params.js equals Parameters.h (id, name, unit, min, max, default, centre)",
           f"{len(cpp)} parameters" if not bad else "; ".join(bad[:8]))
    return cpp


def check_credit():
    problems = []
    readme = read("README.md")
    pat = r"Alexander Holm"
    if not re.search(pat, readme) or not re.search(r"CC[- ]BY 3\.0|Creative Commons Attribution 3\.0", readme) \
            or "Salamander Grand Piano V3" not in readme:
        problems.append("README.md lacks the Salamander Grand Piano V3 / Alexander Holm / CC-BY 3.0 credit")
    credit = ""
    try:
        sys.path.insert(0, os.path.join(ROOT, "Tools", "hybrid", "resynth"))
        import blob
        with open(os.path.join(ROOT, "Source", "DSP", "Data", "piano_model.bin"), "rb") as f:
            sec = blob.parse(f.read())
        meta = sec["META"]
        n = int.from_bytes(meta[:4], "little")
        credit = meta[4:4 + n].decode("utf-8")
        if "Alexander Holm" not in credit or not re.search(r"CC[- ]BY 3\.0", credit) or "Salamander Grand Piano V3" not in credit:
            problems.append(f"the blob's META credit is {credit!r}")
    except Exception as e:  # noqa: BLE001 (any failure to read the blob is a failure of the check)
        problems.append(f"cannot read the blob's META section: {e}")
    report(not problems, "c. CC-BY 3.0 credit to Alexander Holm in README.md and in the blob's META",
           f"META: {credit!r}" if not problems else "; ".join(problems))


def check_readme_table(cpp):
    readme = read("README.md")
    table = readme.split("## Parameters", 1)[-1].split("\n## ", 1)[0]
    ids = re.findall(r"^\|\s*`(\w+)`\s*\|", table, re.MULTILINE)
    expected = [r[0] for r in cpp]
    bad = []
    if sorted(ids) != sorted(expected):
        bad.append(f"missing {sorted(set(expected) - set(ids))}, extra {sorted(set(ids) - set(expected))}, "
                   f"{len(ids)} rows for {len(expected)} parameters")
    m = re.search(r"All (\d+) parameters", table)
    if not m or int(m.group(1)) != len(expected):
        bad.append(f"the table's intro says {m.group(1) if m else 'no count'}, Parameters.h has {len(expected)}")
    report(not bad, "d. README parameter table lists every parameter", f"{len(ids)} rows" if not bad else "; ".join(bad))


def check_paths():
    missing = []
    seen = 0
    for rel in ("README.md", "AGENTS.md"):
        for tok in re.findall(r"`([^`\n]+)`", read(rel)):
            first = tok.split()[0] if tok.split() else ""
            first = first.rstrip(".,;:)")
            if not re.match(r"^(Source|Tools|Tests|docs|frontend)/", first):
                continue
            if any(c in first for c in "*<>{}[]$") or first.endswith("/...") or first.startswith("frontend/dist"):
                continue                      # patterns, and frontend/dist (build output, git-ignored)
            first = re.sub(r"/\.\w+$", "", first)   # "PluginEditor.h/.cpp" names two files: check the first
            seen += 1
            if not os.path.exists(os.path.join(ROOT, first)):
                missing.append(f"{rel}: {first}")
    report(not missing, "e. paths named in README.md and AGENTS.md exist",
           f"{seen} paths" if not missing else "; ".join(sorted(set(missing))[:12]))


def check_fences():
    odd = []
    for rel in files():
        if rel.endswith(".md"):
            n = len(re.findall(r"^\s*```", read(rel), re.MULTILINE))
            if n % 2:
                odd.append(f"{rel} ({n})")
    report(not odd, "f. every .md has an even number of ``` fence lines", "; ".join(odd))


def main():
    check_stale()
    cpp = check_params()
    check_credit()
    check_readme_table(cpp)
    check_paths()
    check_fences()
    print(f"{'ALL PASS' if not fails else str(fails) + ' FAILED'}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
