# Extracts the shaders of data/shaders/{pso,vso}.big (a BIG4 archive with RefPack entries).
#   python -I tools/big_extract.py <archive.big> <output_folder>
import os, struct, sys


def refpack(src):
    """RefPack decompressor (header 10 FB + 24-bit size)."""
    p = 0
    flags = src[0]
    if src[1] != 0xFB:
        raise ValueError("not RefPack")
    p = 2
    big = flags & 0x80
    if flags & 0x01:  # compressed size present
        p += 4 if big else 3
    size = int.from_bytes(src[p:p + (4 if big else 3)], "big")
    p += 4 if big else 3
    out = bytearray()
    while p < len(src):
        b0 = src[p]
        if b0 < 0x80:
            b1 = src[p + 1]; p += 2
            lit = b0 & 3
            out += src[p:p + lit]; p += lit
            n = ((b0 >> 2) & 7) + 3
            off = ((b0 & 0x60) << 3) + b1 + 1
        elif b0 < 0xC0:
            b1, b2 = src[p + 1], src[p + 2]; p += 3
            lit = b1 >> 6
            out += src[p:p + lit]; p += lit
            n = (b0 & 0x3F) + 4
            off = ((b1 & 0x3F) << 8) + b2 + 1
        elif b0 < 0xE0:
            b1, b2, b3 = src[p + 1], src[p + 2], src[p + 3]; p += 4
            lit = b0 & 3
            out += src[p:p + lit]; p += lit
            n = ((b0 & 0x0C) << 6) + b3 + 5
            off = ((b0 & 0x10) << 12) + (b1 << 8) + b2 + 1
        elif b0 < 0xFC:
            p += 1
            lit = ((b0 & 0x1F) << 2) + 4
            out += src[p:p + lit]; p += lit
            continue
        else:
            p += 1
            lit = b0 & 3
            out += src[p:p + lit]; p += lit
            break
        for _ in range(n):
            out.append(out[-off])
    if len(out) != size:
        raise ValueError(f"size {len(out)} != {size}")
    return bytes(out)


def main():
    big, outdir = sys.argv[1], sys.argv[2]
    d = open(big, "rb").read()
    if d[:4] not in (b"BIG4", b"BIGF"):
        sys.exit("not a BIG archive")
    count, = struct.unpack_from(">I", d, 8)
    os.makedirs(outdir, exist_ok=True)
    p = 16
    for _ in range(count):
        off, size = struct.unpack_from(">II", d, p); p += 8
        end = d.index(b"\0", p); name = d[p:end].decode("latin-1"); p = end + 1
        data = d[off:off + size]
        if data[1:2] == b"\xfb":
            data = refpack(data)
        path = os.path.join(outdir, os.path.basename(name))
        open(path, "wb").write(data)
        print(f"{os.path.basename(name):40s} {len(data):6d}  {data[:4].hex()}")


if __name__ == "__main__":
    main()
