"""Count shader footer types per archive, and where non-pixel shaders live.

Usage: python -I footer_types.py <game_dir>
Writes nonpixel_hashes.txt (hash, type, archive, resource magic) next to this script.
"""
import collections
import glob
import multiprocessing
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import scan_game_shaders as s  # noqa: E402


def one(path):
    types = collections.Counter()
    rows = []
    with open(path, "rb") as f:
        f.seek(-8, 2)
        count = struct.unpack(">I", f.read(4))[0]
        size = f.seek(0, 2)
        f.seek(size - 8 - count * 28)
        t = f.read(count * 28)
        for n in range(count):
            _, off, ln = struct.unpack(">20sII", t[n * 28:n * 28 + 28])
            f.seek(off)
            d = f.read(ln)
            dec = s.lbp_decompress(d)
            buf = dec if dec else d
            j = 0
            while True:
                j = buf.find(b"OrbShdr", j)
                if j < 0:
                    break
                bits = struct.unpack_from("<I", buf, j + 8)[0]
                ty = (bits >> 2) & 0xF
                types[ty] += 1
                if ty != 0:
                    rows.append((struct.unpack_from("<Q", buf, j + 16)[0], ty, os.path.basename(path), d[:4]))
                j += 7
    return path, types, rows


def main():
    game = sys.argv[1]
    files = glob.glob(os.path.join(game, "*.farc")) + glob.glob(os.path.join(game, "gamedata", "**", "*.farc"), recursive=True)
    total = collections.Counter()
    rows = []
    with multiprocessing.Pool(12) as p:
        for path, types, r in p.imap_unordered(one, files):
            total.update(types)
            rows += r
    print("footer types over all archives:", dict(total))
    by = collections.Counter((r[1], r[2], r[3]) for r in rows)
    for k, v in by.most_common(20):
        print("  type", k[0], k[1], k[2], v)
    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "nonpixel_hashes.txt")
    with open(out, "w") as f:
        for h, ty, arc, m in rows:
            f.write(f"{h:016x} {ty} {arc} {m!r}\n")


if __name__ == "__main__":
    main()
