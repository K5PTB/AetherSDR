#!/usr/bin/env python3
"""Check our PSK Reporter datagrams as Wireshark's IPFIX dissector decodes them (tshark -V text, TZ=UTC) against the
spots the driver gave the spotter, and the templates against WSJT-X 3.0.2's (Network/PSKReporterIPFIX.cpp).

Usage: TZ=UTC tshark -r spots.pcap -d udp.port==<port>,cflow -V > spots.txt; compare.py driver.jsonl spots.txt
"""
import calendar
import json
import re
import sys
import time

drv = [json.loads(l) for l in open(sys.argv[1]) if l.strip()]
text = open(sys.argv[2]).read().splitlines()
fails = 0

def check(ok, msg):
    global fails
    print(("  ok   " if ok else "  FAIL ") + msg)
    fails += not ok

# Templates: id -> [(type, length, pen)]
templates, cur, scope = {}, None, {}
for i, l in enumerate(text):
    m = re.search(r'Template Id: (\d+)', l)
    if m:
        cur = int(m.group(1)); templates[cur] = []
        continue
    m = re.search(r'Field \(\d+/\d+\)( \[Scope\])?:\s+(\S+)', l)
    if m and cur is not None:
        ftype, length, pen = None, None, None
        for k in text[i + 1:i + 6]:
            mt = re.search(r'= Type: (\d+)', k) or re.search(r'= Type: \S+ \((\d+)\)', k)
            if mt and ftype is None: ftype = int(mt.group(1))
            ml = re.search(r'Length: (\d+)', k)
            if ml and length is None: length = int(ml.group(1))
            mp = re.search(r'PEN: .*\((\d+)\)', k)
            if mp: pen = int(mp.group(1))
        templates[cur].append((ftype, length, pen))
        if m.group(1): scope[cur] = scope.get(cur, 0) + 1
V = 65535
wsjtx = {
    0x50e3: [(1, V, 30351), (5, 5, 30351), (6, 1, 30351), (10, V, 30351), (3, V, 30351), (11, 1, 30351), (150, 4, None)],
    0x50e2: [(2, V, 30351), (4, V, 30351), (8, V, 30351), (9, V, 30351), (13, V, 30351)],
}
print("Templates, against WSJT-X 3.0.2's:")
for tid, fields in wsjtx.items():
    check(templates.get(tid) == fields, f"template {tid:#06x}: {templates.get(tid)}")
check(scope.get(0x50e2) == 1, "the receiver template is scoped by its callsign (one scope field)")

# Data records, in order.
def records(set_id):
    out, rec, inset = [], None, False
    for l in text:
        m = re.search(r'Set \d+ \[id=(\d+)\]', l)
        if m:
            inset = int(m.group(1)) == set_id
            continue
        if not inset: continue
        if re.match(r'\s+Flow \d+$', l):
            rec = {}; out.append(rec); continue
        m = re.search(r'Type (\d+): Value \(hex bytes\): ([0-9a-f ]+)', l)
        if m and rec is not None:
            rec.setdefault(int(m.group(1)), bytes.fromhex(m.group(2).replace(' ', '')))
        m = re.search(r'StartTime: (\w+ +\d+, \d+ [\d:]+)', l)
        if m and rec is not None:
            rec[150] = calendar.timegm(time.strptime(m.group(1), '%b %d, %Y %H:%M:%S'))
    return out

rx = records(0x50e2)
want_rx = next(d for d in drv if 'receiver' in d)
print("\nReceiver record:")
check(len(rx) == 1, f"one receiver record ({len(rx)})")
if rx:
    r = rx[0]
    s = lambda t: r.get(t, b'').decode('utf-8')
    check(s(2) == want_rx['receiver'], f"receiverCallsign {s(2)!r}")
    check(s(4) == want_rx['locator'], f"receiverLocator {s(4)!r}")
    check(s(8) == want_rx['software'], f"decodingSoftware {s(8)!r}")
    check(s(9) == want_rx['antenna'], f"antennaInformation {s(9)!r}")
    check(s(13) == want_rx['rig'], f"rigInformation {s(13)!r}")

tx = records(0x50e3)
want_tx = [d for d in drv if 'sender' in d]
print("\nSender records:")
check(len(tx) == len(want_tx), f"{len(tx)} sender records for {len(want_tx)} spots")
for r, w in zip(tx, want_tx):
    call = r.get(1, b'').decode()
    freq = int.from_bytes(r.get(5, b'\0'), 'big')
    snr = int.from_bytes(r.get(6, b'\0'), 'big', signed=True)
    mode = r.get(10, b'').decode()
    loc = r.get(3, b'').decode()
    src = int.from_bytes(r.get(11, b'\0'), 'big')
    check(call == w['sender'] and freq == int(w['frequencyHz']) and snr == w['snr'] and mode == w['mode']
          and loc == w['locator'] and src == 1 and r.get(150) == int(w['flowStartSeconds']),
          f"{call} {freq} Hz {snr} dB {mode} {loc} source {src} t {r.get(150)}")
print(f"\n{'PASS' if not fails else 'FAILED'} ({fails} failure{'s' if fails != 1 else ''})")
sys.exit(1 if fails else 0)
