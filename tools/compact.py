# One line per function in [lo, hi): size, functions it calls, and the large structure offsets it touches.
#   python -I tools/compact.py <lo_hex> <hi_hex>
# Listing: the file made by listing.py (environment variable LIST, default listing.txt).
import os, re, sys
lo, hi = int(sys.argv[1], 16), int(sys.argv[2], 16)
funcs = {}; cur = None
for line in open(os.environ.get("LIST", "listing.txt")):
    if line.startswith("== sub_"): cur = int(line[7:15], 16); funcs[cur] = []
    else: funcs[cur].append(line.strip())
for f in sorted(funcs):
    if not lo <= f < hi: continue
    ins = funcs[f]; t = "\n".join(ins)
    calls = list(dict.fromkeys(re.findall(r"^bl 0x([0-9a-f]+)", t, re.M)))
    offs = sorted(set(int(x) for x in re.findall(r"(?<![0-9x-])([0-9]{4,5})\(r\d+\)", t) if int(x) >= 1000))
    print(f"{f:08X} n{len(ins):4d} calls[{' '.join(c[2:] for c in calls[:10])}] offs{offs[:14]}")
