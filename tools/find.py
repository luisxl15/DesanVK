# python -I tools/find.py "regex1" "regex2" ...: functions whose body matches every pattern.
# Listing: the file made by listing.py (environment variable LIST, default listing.txt).
import os
LIST = os.environ.get("LIST", "listing.txt")
import re, sys
funcs = {}; cur = None
for line in open(LIST):
    if line.startswith("== sub_"): cur = int(line[7:15], 16); funcs[cur] = []
    else: funcs[cur].append(line.strip())
for f in sorted(funcs):
    t = "\n".join(funcs[f])
    if all(re.search(p, t, re.M) for p in sys.argv[1:]):
        print(f"{f:08X} n{len(funcs[f])}")
