#!/usr/bin/env python3
"""Summarise a vkmark-ab.sh run: median and min-max per config, for the score and each scene, and the change of each
config's median against base. A change counts only if every run of the config is outside base's min-max range."""
import re, sys, glob, os, statistics as st

out = sys.argv[1]
order = ["base", "step6a", "step6a-on", "step7-tess-wip", "step7-tess-wip-on"]
runs = {}   # config -> list of {metric: value}
for path in sorted(glob.glob(os.path.join(out, "*.log"))):
    m = re.match(r"(\d+)-(.+)\.log$", os.path.basename(path))
    if not m or m.group(2) not in order:
        continue
    vals = {}
    for line in open(path, errors="replace"):
        s = re.match(r"\[(\S+)\] (.*?): FPS: (\d+)", line)
        if s:
            vals[f"{s.group(1)} {s.group(2)}"] = int(s.group(3))
        s = re.search(r"vkmark Score: (\d+)", line)
        if s:
            vals["SCORE"] = int(s.group(1))
    if "SCORE" in vals:
        runs.setdefault(m.group(2), []).append(vals)
    else:
        print(f"no score in {path} (crashed or stopped)")

cfgs = [c for c in order if c in runs]
metrics = ["SCORE"] + [k for k in runs[cfgs[0]][0] if k != "SCORE"]
print(f"runs per config: " + ", ".join(f"{c} {len(runs[c])}" for c in cfgs))
w = 34
print(f"{'':{w}}" + "".join(f"{c:>22}" for c in cfgs))
for k in metrics:
    row, base = f"{k:{w}}", [r[k] for r in runs.get("base", []) if k in r]
    for c in cfgs:
        v = [r[k] for r in runs[c] if k in r]
        if not v:
            row += f"{'-':>22}"; continue
        med = st.median(v); cell = f"{med:.0f} ({min(v)}-{max(v)})"
        if c != "base" and base:
            d = (med / st.median(base) - 1) * 100
            sure = min(v) > max(base) or max(v) < min(base)
            cell += f" {d:+.0f}%{'*' if sure else ''}"
        row += f"{cell:>22}"
    print(row)
print("\nmedian (min-max) FPS, change of the median vs base; * = every run outside base's range")
