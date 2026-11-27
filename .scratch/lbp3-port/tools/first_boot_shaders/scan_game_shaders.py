"""Find every PS4 shader in LBP3's game files and match them to a shadPS4 shader cache.

For each .farc: walk the FARC table, decompress each LBP resource (chunked zlib
after the header; chunks stored raw when their two sizes are equal), find every
OrbShdr footer, read its shader hash and code length, and locate the code start
(the s_mov_b32 vcc_hi token whose literal points at the footer, as shadPS4's
SearchBinaryInfo does). Raw files (eboot, prx) are searched as they are.

Writes the code of every shader whose hash the cache knows to <out>/<hash>.bin
and prints coverage for all cached programs and for live ones (.spv written on
or after --live-since).

Usage: python -I scan_game_shaders.py <game_dir> <cache_dir> <out_dir> [--live-since YYYY-MM-DD]
"""
import datetime
import multiprocessing
import os
import re
import struct
import sys
import zlib

SIG = b"OrbShdr"
TOKEN = struct.pack("<I", 0xBEEB03FF)


def lbp_decompress(data):
    """Best effort: the chunk table is u16 1, u16 count, count x (u16 packed, u16 unpacked)."""
    for off in range(0, 48):
        if off + 4 > len(data):
            break
        one, n = struct.unpack_from(">HH", data, off)
        if one != 1 or n == 0 or n > 8192:
            continue
        tbl = off + 4
        if tbl + n * 4 > len(data):
            continue
        pairs = [struct.unpack_from(">HH", data, tbl + 4 * i) for i in range(n)]
        start = tbl + n * 4
        if start + sum(c for c, _ in pairs) > len(data):
            continue
        out = bytearray()
        p = start
        ok = True
        for c, d in pairs:
            blob = data[p:p + c]
            p += c
            if c == d:
                out += blob
                continue
            try:
                piece = zlib.decompress(blob)
            except zlib.error:
                ok = False
                break
            if d and len(piece) != d:
                ok = False
                break
            out += piece
        if ok and out:
            return bytes(out)
    return None


def shaders_in(buf):
    """Yield (hash, code bytes or None) for each OrbShdr footer in buf."""
    j = 0
    while True:
        j = buf.find(SIG, j)
        if j < 0:
            return
        if j + 32 <= len(buf):
            bits = struct.unpack_from("<I", buf, j + 8)[0]
            length = (bits >> 8) & 0xFFFFFF
            h = struct.unpack_from("<Q", buf, j + 16)[0]
            code = None
            # the code starts with s_mov_b32 vcc_hi, lit; footer at code + (lit + 1) * 8
            lo = max(0, j - length - 0x400)
            k = buf.rfind(TOKEN, lo, j)
            while k >= 0:
                if k % 4 == j % 4 and k + 8 <= len(buf):
                    lit = struct.unpack_from("<I", buf, k + 4)[0]
                    if k + (lit + 1) * 8 == j:
                        code = buf[k:k + length] if length else None
                        break
                k = buf.rfind(TOKEN, lo, k)
            if code is None and length:
                # No vcc_hi token: a Shdr container's shader. Its code starts at
                # Shdr + 16 + (u32 at Shdr + 24), the nearest Shdr header before the footer.
                sh = buf.rfind(b"Shdr", 0, j)
                if sh >= 0 and sh + 28 <= j:
                    start = sh + 16 + struct.unpack_from("<I", buf, sh + 24)[0]
                    if start + length <= j:
                        code = buf[start:start + length]
            yield h, code
        j += len(SIG)


def scan_file(args):
    path, wanted = args
    found = {}
    footers = 0
    no_code = 0

    def take(buf):
        nonlocal footers, no_code
        for h, code in shaders_in(buf):
            footers += 1
            if code is None:
                no_code += 1
            if h in wanted and code is not None and h not in found:
                found[h] = code

    with open(path, "rb") as f:
        size = f.seek(0, 2)
        f.seek(max(0, size - 8))
        tail = f.read(8)
        if path.lower().endswith(".farc") and tail[4:] == b"FARC":
            count = struct.unpack(">I", tail[:4])[0]
            f.seek(size - 8 - count * 28)
            table = f.read(count * 28)
            for n in range(count):
                _sha, off, length = struct.unpack(">20sII", table[n * 28:(n + 1) * 28])
                f.seek(off)
                data = f.read(length)
                take(data)
                dec = lbp_decompress(data)
                if dec:
                    take(dec)
        else:
            f.seek(0)
            take(f.read())
    hashes_seen = set()
    return path, footers, no_code, found


def main():
    game_dir, cache_dir, out_dir = sys.argv[1:4]
    live_since = None
    if "--live-since" in sys.argv:
        live_since = datetime.datetime.fromisoformat(sys.argv[sys.argv.index("--live-since") + 1])

    pat = re.compile(r"^0x([0-9a-f]{16})_\d+\.spv$")
    all_pgm, live_pgm = set(), set()
    for e in os.scandir(cache_dir):
        m = pat.match(e.name)
        if not m:
            continue
        h = int(m.group(1), 16)
        all_pgm.add(h)
        if live_since and datetime.datetime.fromtimestamp(e.stat().st_mtime) >= live_since:
            live_pgm.add(h)

    files = []
    for root, _dirs, names in os.walk(game_dir):
        for name in names:
            low = name.lower()
            if low.endswith(".farc") or low == "eboot.bin" or low.endswith(".prx") or low.endswith(".sprx"):
                files.append(os.path.join(root, name))
    files.sort(key=lambda p: -os.path.getsize(p))

    os.makedirs(out_dir, exist_ok=True)
    found = {}
    total_footers = total_no_code = 0
    with multiprocessing.Pool(min(12, os.cpu_count() or 4)) as pool:
        for path, footers, no_code, got in pool.imap_unordered(scan_file, [(p, all_pgm) for p in files]):
            total_footers += footers
            total_no_code += no_code
            for h, code in got.items():
                found.setdefault(h, (code, path))
            if footers:
                print(f"  {os.path.relpath(path, game_dir)}: {footers} shaders", flush=True)

    for h, (code, _path) in found.items():
        with open(os.path.join(out_dir, f"{h:016x}.bin"), "wb") as f:
            f.write(code)

    print(f"files scanned: {len(files)}")
    print(f"shader footers in the game files: {total_footers} (code start not found: {total_no_code})")
    print(f"cached programs: {len(all_pgm)}, found in game files: {len(all_pgm & found.keys())}")
    if live_since:
        print(f"live programs (.spv since {live_since.date()}): {len(live_pgm)}, "
              f"found: {len(live_pgm & found.keys())}")
        missing = sorted(live_pgm - found.keys())
        with open(os.path.join(out_dir, "_missing_live.txt"), "w") as f:
            f.writelines(f"{h:016x}\n" for h in missing)
        print(f"missing live programs listed in {out_dir}\\_missing_live.txt")


if __name__ == "__main__":
    main()
