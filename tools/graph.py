# Call graph of the listing: python -I tools/graph.py callers|callees <hex>...
# Listing: the file made by listing.py (environment variable LIST, default listing.txt).
import re, sys, collections
funcs = {}; cur = None
for line in open(__import__("os").environ.get("LIST","listing.txt")):
    if line.startswith("== sub_"): cur = int(line[7:15], 16); funcs[cur] = []
    else: funcs[cur].append(line.strip())
callees = {f: [int(x, 16) for x in re.findall(r"^bl 0x([0-9a-f]+)", "\n".join(ins), re.M)] for f, ins in funcs.items()}
callers = collections.defaultdict(set)
for f, cs in callees.items():
    for c in cs: callers[c].add(f)
mode = sys.argv[1]
for a in sys.argv[2:]:
    v = int(a, 16)
    lst = sorted(callers[v]) if mode == "callers" else list(dict.fromkeys(callees.get(v, [])))
    print(f"{mode} of {v:08X}: " + " ".join(f"{x:08X}({len(funcs.get(x, []))})" for x in lst))
