"""Summary of the CSVs written by DESANVK_PERF_LOG (one row per second).

Only seconds of a running game count, without the first six (shader compilation and loading).
Usage: python -I tools/fps_summary.py <file.csv>...
"""
import csv
import os
import statistics as st
import sys

for path in sys.argv[1:]:
    with open(path, encoding="utf-8") as f:
        rows = [r for r in csv.DictReader(f) if r.get("in_game") == "1" and r.get("steps")]
    while rows and float(rows[-1]["fps"]) == 0:
        rows.pop()
    rows = rows[6:-1]
    name = os.path.splitext(os.path.basename(path))[0]
    if len(rows) < 5:
        print(f"{name}: not enough seconds of a game ({len(rows)})")
        continue
    t = [float(r["t"]) for r in rows]
    frames = [int(r["frames"]) for r in rows]
    steps = [int(r["steps"]) for r in rows]
    per_second = sorted((frames[i + 1] - frames[i]) / max(t[i + 1] - t[i], 1) for i in range(len(rows) - 1))
    span = t[-1] - t[0]
    print(f"{name:16} {span:.0f} s | mean {(frames[-1] - frames[0]) / span:.1f} | median {st.median(per_second):.0f} | "
          f"worst second {per_second[0]:.0f} | best {per_second[-1]:.0f} | steps/s {(steps[-1] - steps[0]) / span:.2f}")
