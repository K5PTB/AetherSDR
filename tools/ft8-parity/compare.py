#!/usr/bin/env python3
"""Compare the FT8 window's decodes (ft8_parity_tool TSV) with jt9 run directly (file mode stdout).

Usage: compare.py ours.tsv jt9.txt
A decode is matched by (slot time, message). Reports per-slot counts, decodes only one side has, and the SNR / DT /
frequency differences of matched ones.
"""
import re
import sys
from collections import defaultdict

def ours(path):
    out = {}
    with open(path) as f:
        next(f)
        for line in f:
            utc, snr, dt, hz, msg = line.rstrip('\n').split('\t', 4)
            out.setdefault((utc, ' '.join(msg.split())), (int(snr), float(dt), int(hz)))
    return out

LINE = re.compile(r'^(\d{6})\s+(-?\d+)\s+(-?\d+\.\d)\s+(\d+)\s+~\s+(.*?)\s*(?:a\d)?\s*$')

def jt9(path):
    out = {}
    with open(path) as f:
        for line in f:
            m = LINE.match(line.rstrip())
            if not m:
                continue
            utc, snr, dt, hz, msg = m.groups()
            msg = ' '.join(msg.split())
            out.setdefault((utc, msg), (int(snr), float(dt), int(hz)))
    return out

a, b = ours(sys.argv[1]), jt9(sys.argv[2])
slots = sorted({k[0] for k in a} | {k[0] for k in b})
print(f"{'slot':8}{'ours':>6}{'jt9':>6}{'both':>6}{'only ours':>11}{'only jt9':>10}")
for s in slots:
    ka = {k for k in a if k[0] == s}
    kb = {k for k in b if k[0] == s}
    print(f"{s:8}{len(ka):6}{len(kb):6}{len(ka & kb):6}{len(ka - kb):11}{len(kb - ka):10}")
both = set(a) & set(b)
print(f"\ntotal: ours {len(a)}, jt9 {len(b)}, both {len(both)}, only ours {len(set(a) - set(b))}, only jt9 {len(set(b) - set(a))}")
d = defaultdict(int)
for k in both:
    (sa, da, ha), (sb, db, hb) = a[k], b[k]
    d['snr'] += sa != sb
    d['dt'] += abs(da - db) > 0.051
    d['hz'] += abs(ha - hb) > 1
print(f"matched with a different SNR: {d['snr']}, DT (>0.05 s): {d['dt']}, Hz (>1): {d['hz']}")
for title, keys, src in (("only ours", sorted(set(a) - set(b)), a), ("only jt9", sorted(set(b) - set(a)), b)):
    if keys:
        print(f"\n{title}:")
        for k in keys:
            snr, dt, hz = src[k]
            print(f"  {k[0]} {snr:4d} {dt:5.1f} {hz:5d}  {k[1]}")
