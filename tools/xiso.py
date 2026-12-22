# Reads Xbox 360 disc images (XDVDFS). Usage:
#   xiso.py list <iso>               lists everything (size, path)
#   xiso.py extract <iso> <output> [prefix]   extracts everything (or only what starts with prefix)
import os, struct, sys

MAGIC = b"MICROSOFT*XBOX*MEDIA"
SECTOR = 2048

def open_iso(path):
    f = open(path, "rb")
    for part in (0, 0x18300000, 0xFD90000, 0x2080000):
        f.seek(part + 32 * SECTOR)
        if f.read(20) == MAGIC:
            root_sector, root_size = struct.unpack("<II", f.read(8))
            return f, part, root_sector, root_size
    sys.exit("not an Xbox disc image")

def walk_dir(f, base, sector, size, prefix):
    if size == 0:
        return
    f.seek(base + sector * SECTOR)
    table = f.read(size)
    stack, seen = [0], set()
    while stack:
        off = stack.pop()
        if off in seen or off * 4 + 14 > len(table):
            continue
        seen.add(off)
        left, right, sec, sz, attr, nlen = struct.unpack_from("<HHIIBB", table, off * 4)
        if left == 0xFFFF:
            continue
        name = table[off * 4 + 14: off * 4 + 14 + nlen].decode("latin-1")
        path = prefix + name
        if attr & 0x10:
            yield ("d", path, sec, sz)
            yield from walk_dir(f, base, sec, sz, path + "/")
        else:
            yield ("f", path, sec, sz)
        if left: stack.append(left)
        if right: stack.append(right)

def main():
    cmd, iso = sys.argv[1], sys.argv[2]
    f, base, rs, rz = open_iso(iso)
    entries = list(walk_dir(f, base, rs, rz, ""))
    if cmd == "list":
        tot = 0
        for k, p, s, z in sorted(entries, key=lambda e: e[1].lower()):
            if k == "f":
                tot += z
                print(f"{z:12d}  {p}")
        print(f"# {sum(1 for e in entries if e[0]=='f')} files, {tot/2**30:.2f} GiB, partition at {hex(base)}")
    elif cmd == "extract":
        out = sys.argv[3]
        pre = sys.argv[4].lower() if len(sys.argv) > 4 else ""
        for k, p, s, z in entries:
            if k != "f" or not p.lower().startswith(pre):
                continue
            dst = os.path.join(out, *p.split("/"))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            f.seek(base + s * SECTOR)
            left = z
            with open(dst, "wb") as o:
                while left:
                    chunk = f.read(min(left, 1 << 24))
                    o.write(chunk)
                    left -= len(chunk)
            print(z, p)

if __name__ == "__main__":
    main()
