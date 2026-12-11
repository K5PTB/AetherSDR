#!/usr/bin/env python3
"""Compare what our UDP server sent (ft8_udp_driver "sent" lines) with what WSJT-X's MessageServer decoded
(udp_oracle lines), field by field, and the requests the oracle sent with what our server received.

Usage: compare.py driver.jsonl oracle.jsonl
"""
import json
import sys

drv = [json.loads(l) for l in open(sys.argv[1]) if l.strip()]
orc = [json.loads(l) for l in open(sys.argv[2]) if l.strip()]
sent = [d for d in drv if 'sent' in d]
got = [d for d in drv if 'got' in d]
fails = 0

def check(ok, text):
    global fails
    print(("  ok   " if ok else "  FAIL ") + text)
    fails += not ok

kinds = {'heartbeat': 'client_opened', 'status': 'status', 'decode': 'decode', 'clear': 'clear',
         'qso_logged': 'qso_logged', 'logged_adif': 'logged_adif', 'close': 'close'}
print("Messages we sent, as WSJT-X's MessageServer decoded them:")
for kind, okind in kinds.items():
    ours = [s for s in sent if s['sent'] == kind]
    theirs = [o for o in orc if o['msg'] == okind]
    if kind == 'status':
        theirs = theirs[:len(ours)]   # later Status messages follow requests
    check(len(theirs) >= len(ours) and len(ours) > 0, f"{kind}: sent {len(ours)}, decoded {len(theirs)}")
    for s, o in zip(ours, theirs):
        for k, v in s.items():
            if k in ('sent', 'id'):
                continue
            if kind == 'logged_adif':
                check(v in o['adif'] and '<EOH>' in o['adif'] and 'programid' in o['adif'], f"{kind}: the record, behind an ADIF header")
                continue
            check(o.get(k) == v, f"{kind}.{k}: sent {v!r}, decoded {o.get(k)!r}")

print("\nRequests WSJT-X's MessageServer sent, as our server read them:")
want = [
    ('reply', {'timeMs': 45285000.0, 'snr': -11, 'dt': '0.30', 'df': 1234.0, 'mode': '~', 'message': 'CQ W1AW FN31',
               'lowConfidence': False, 'modifiers': 2}),
    ('halt_tx', {'autoOnly': True}),
    ('free_text', {'text': 'TEST 123', 'send': False}),
    ('location', {'grid': 'EM12AB'}),   # WSJT-X's validator upper-cases the subsquare too (MaidenheadLocatorValidator.cpp:62-67)
    ('configure', {'mode': 'FT4', 'frequencyTolerance': 33.0, 'submode': '', 'trPeriod': 7.0, 'rxDf': 1777.0,
                   'dxCall': 'K1ABC', 'dxGrid': 'FN42', 'generate': True}),
    ('clear', {'window': 2}),
]
for name, fields in want:
    g = [x for x in got if x['got'] == name]
    check(len(g) == 1, f"{name}: received once")
    for k, v in fields.items():
        if g:
            check(g[0].get(k) == v, f"{name}.{k}: sent {v!r}, read {g[0].get(k)!r}")
acc = sorted(x['type'] for x in got if x['got'] == 'accepted')
ref = {x['type']: x['why'] for x in got if x['got'] == 'refused'}
print(f"  accepted types {acc}; refused {ref}")
check(13 in acc, "highlight_callsign (type 13) accepted")
check(7 in acc, "replay (type 7) accepted")
check(14 in ref, "switch_configuration (type 14) refused, as documented in VARIANCES")
print(f"\n{'PASS' if not fails else 'FAILED'} ({fails} failure{'s' if fails != 1 else ''})")
sys.exit(1 if fails else 0)
