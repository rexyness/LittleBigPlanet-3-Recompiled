"""How many live pipelines could a first-boot builder make, given the per-variant results?

A pipeline is live when every stage variant it names has a live meta (both versions current).
It can be prebuilt when every one of those variants re-translated identically.
Blocked pipelines are split by the first missing reason: geometry, rescaled, no code.

Usage: python -I pipeline_coverage.py <cache_dir> <results.txt>
"""
import collections
import os
import re
import struct
import sys

M = (1 << 64) - 1
K = [0x03101c0edb07dfca, 0x0b2a33469cd0355a, 0x2949baf9d0b695fd, 0x33c89263dcb0a389,
     0x3a0615bd0d8d3a5e, 0x3d19e6252d1eb891, 0x4d3d6de48b31b76a, 0x5ed16706fc9e0eb1,
     0x8079a39da0f7bae3, 0x8e1db4f9563309a5, 0x8f2b909cf6507ceb, 0xb0bb8b371aa7cb79,
     0xc9311bbdd52ae955, 0xd7506ff3bef3fd6c, 0xebb656d6240b4b34, 0xec6a8d0b0f8c9aed,
     0xfdf2b5d50f5db65d]
SIZES = [(1280, 720), (1920, 1080), (2560, 1440), (3840, 2160), (2560, 1080), (3440, 1440),
         (3840, 1600), (3840, 1080), (4480, 1260)]


def salt(x, w, h):
    key = 0x5245533134343000 if (w, h) == (2560, 1440) else (0x5245530000000000 | (w << 20) | h)
    z = x ^ key
    z = ((z ^ (z >> 30)) * 0xbf58476d1ce4e5b9) & M
    z = ((z ^ (z >> 27)) * 0x94d049bb133111eb) & M
    return z ^ (z >> 31)


def combine(seed, h):
    return (seed ^ ((h + 0x9e3779b9 + ((seed << 12) & M) + (seed >> 4)) & M)) & M


cache, results = sys.argv[1], sys.argv[2]
salted = {salt(k, w, h) for k in K for w, h in SIZES}

# variant (perm hash) -> program hash, from the .spv names <pgm>_<idx>.spv
perm_to_pgm = {}
pat = re.compile(r"^0x([0-9a-f]{16})_(\d+)\.spv$")
live_meta = set()
for e in os.scandir(cache):
    m = pat.match(e.name)
    if m:
        pgm, idx = int(m.group(1), 16), int(m.group(2))
        perm_to_pgm[combine(pgm, idx)] = pgm
    elif e.name.endswith(".meta"):
        with open(e.path, "rb") as f:
            mv, bv = struct.unpack("<II", f.read(8))
        if (mv, bv) == (6, 8):
            live_meta.add(int(e.name[2:18], 16))

result = {}
stage_of = {}
for line in open(results):
    _, name, stage, res = line.split()
    v = int(name[2:], 16)
    result[v] = res
    stage_of[v] = stage

tally = collections.Counter()
for e in os.scandir(cache):
    if not e.name.endswith(".key"):
        continue
    with open(e.path, "rb") as f:
        data = f.read()
    version, is_compute = struct.unpack_from("<II", data, 0)
    if version != 3:
        tally["key version"] += 1
        continue
    if is_compute:
        stages = [struct.unpack_from("<Q", data, 8)[0]]
        kind = "compute"
    else:
        stages = [h for h in struct.unpack_from("<6Q", data, 8) if h]
        kind = "graphics"
    if not all(h in live_meta for h in stages):
        tally[f"{kind} stale"] += 1
        continue
    tally[f"{kind} live"] += 1
    if all(result.get(h) == "same" for h in stages):
        tally[f"{kind} prebuildable"] += 1
        continue
    reason = "other"
    for h in stages:
        if result.get(h) == "same":
            continue
        if h not in result:
            reason = "geometry (not tested)"
            break
        pgm = perm_to_pgm.get(h)
        if pgm in salted:
            reason = f"rescaled {stage_of[h]}"
            break
        reason = f"no code: {stage_of[h]}"
    tally[f"{kind} blocked by {reason}"] += 1

for k in sorted(tally):
    print(f"{k:40} {tally[k]}")
