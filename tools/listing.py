# Extracts the disassembly (the comments in the generated code) of every function in [lo, hi).
#   python -I tools/listing.py <lo_hex> <hi_hex> <generated/default> > listing.txt
import re, sys, glob, os
lo, hi = int(sys.argv[1], 16), int(sys.argv[2], 16)
root = sys.argv[3]
out = {}
for path in glob.glob(os.path.join(root, "*_recomp.*.cpp")):
    text = open(path, encoding="utf-8", errors="replace").read()
    for m in re.finditer(r"^DEFINE_REX_FUNC\(sub_([0-9A-F]+)\) \{(.*?)(?=^DEFINE_REX_FUNC|\Z)", text, re.M | re.S):
        va = int(m[1], 16)
        if lo <= va < hi:
            out[va] = re.findall(r"^\s*// ([a-z][a-z0-9.]* ?.*|blr|bctrl|bctr|nop)$", m[2], re.M)
for va in sorted(out):
    print(f"== sub_{va:08X} ({len(out[va])})")
    for ins in out[va]:
        print("   " + ins.strip())
