"""Where are the missing live shaders? Search every archive entry for their hashes.

For each hit, report whether it sits in an OrbShdr footer (hash at footer + 16), the
footer's code length, and the bytes just before the footer; then try code start =
footer - length and save that guess to <out>/<hash>.bin (marked as a guess in the log).

Usage: python -I find_missing.py <game_dir> <missing.txt> <out_dir>
"""
import glob
import os
import struct
import sys
from multiprocessing import Pool

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import scan_game_shaders as s  # noqa: E402

MISSING = []


def init(missing):
    global MISSING
    MISSING = missing


def one(path):
    hits = []
    pats = [(h, struct.pack("<Q", h)) for h in MISSING]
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
            for h, pb in pats:
                k = buf.find(pb)
                while k >= 0:
                    footer = k - 16
                    in_footer = footer >= 0 and buf[footer:footer + 7] == b"OrbShdr"
                    length = guess = None
                    if in_footer:
                        bits = struct.unpack_from("<I", buf, footer + 8)[0]
                        length = (bits >> 8) & 0xFFFFFF
                        if length and footer - length >= 0:
                            guess = buf[footer - length:footer]
                    hits.append((h, os.path.basename(path), n, buf[:4] if dec is None else d[:4],
                                 in_footer, length, guess[:8].hex() if guess else None, guess))
                    k = buf.find(pb, k + 1)
    return hits


def main():
    game, missing_file, out = sys.argv[1:4]
    missing = [int(l, 16) for l in open(missing_file) if l.strip()]
    files = glob.glob(os.path.join(game, "*.farc")) + glob.glob(os.path.join(game, "gamedata", "**", "*.farc"), recursive=True)
    os.makedirs(out, exist_ok=True)
    seen = set()
    with Pool(12, initializer=init, initargs=(missing,)) as p:
        for hits in p.imap_unordered(one, files):
            for h, arc, n, magic, in_footer, length, head, guess in hits:
                print(f"{h:016x} {arc} entry {n} magic {magic!r} footer={in_footer} len={length} starts {head}", flush=True)
                if guess and h not in seen:
                    seen.add(h)
                    with open(os.path.join(out, f"{h:016x}.bin"), "wb") as f:
                        f.write(guess)
    print(f"missing searched: {len(missing)}, found with a footer: {len(seen)}")


if __name__ == "__main__":
    main()
