#!/usr/bin/env python3
"""Compare the real Ft8QsoPanel's Generate Std Msgs with the independent WSJT-X genStdMsgs port.

  python3 tools/ft8-stdmsgs/compare.py --driver build/ft8_stdmsgs_driver

Per case, Tx1..Tx6 of the port (wsjtx_stdmsgs_port.py, frozen: see FROZEN.sha256) are compared with the panel's boxes.
ANY difference fails unless a candidate variance in variances.py explains it (each cites the WSJT-X file:line).
  --tamper ours|port   change one text on a side: the run must FAIL
"""
import argparse
import hashlib
import importlib.util
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import make_cases                      # noqa: E402
import variances                       # noqa: E402

SANDBOX = "/usr/bin/sandbox-exec"
SANDBOX_PROFILE = ('(version 1)(allow default)(deny network*)(allow network* (local ip "localhost:*"))'
                   '(allow network* (remote ip "localhost:*"))(allow network* (remote unix-socket))(allow network* (local unix-socket))')
FIELDS = ['tx1', 'tx2', 'tx3', 'tx4', 'tx5', 'tx6']


def load_port():
    path = os.path.join(HERE, 'wsjtx_stdmsgs_port.py')
    got = hashlib.sha256(open(path, 'rb').read()).hexdigest()
    frozen = dict(reversed(l.split()) for l in open(os.path.join(HERE, 'FROZEN.sha256')))
    if got != frozen['wsjtx_stdmsgs_port.py']:
        sys.exit('FAIL: wsjtx_stdmsgs_port.py (%s) is not the frozen port (%s)' % (got, frozen['wsjtx_stdmsgs_port.py']))
    spec = importlib.util.spec_from_file_location('wsjtx_stdmsgs_port', path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod, got


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--driver', required=True)
    ap.add_argument('--tamper', choices=['ours', 'port'])
    ap.add_argument('--dump')
    ap.add_argument('--only')
    args = ap.parse_args()
    port, sha = load_port()
    variances.CTX['port'] = port
    cases = make_cases.cases()
    if args.only:
        cases = [c for c in cases if args.only in c['name']]
    work = tempfile.mkdtemp(prefix='ft8-stdmsgs-')
    path = os.path.join(work, 'input.json')
    json.dump(cases, open(path, 'w'))
    cmd = [args.driver, path]
    if os.path.exists(SANDBOX):
        cmd = [SANDBOX, '-p', SANDBOX_PROFILE] + cmd
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=7200)
    ours = {}
    for l in p.stdout.splitlines():
        try:
            r = json.loads(l)
            ours[r['name']] = r
        except (ValueError, KeyError):
            pass
    if p.returncode != 0 or len(ours) != len(cases):
        sys.stderr.write(p.stderr[-1500:])
        sys.exit('FAIL: driver exit %d, %d of %d cases answered' % (p.returncode, len(ours), len(cases)))

    rows = []
    for c in cases:
        s = port.State(**make_cases.to_state(c))
        if c['rr73'] == 2:
            port.txrb4_double_clicked(s)
        tx = port.gen_std_msgs(s, str(c['rpt']))
        rows.append((c, tx, ours[c['name']]))
    if args.tamper:
        c, tx, o = rows[0]
        if args.tamper == 'ours':
            o['tx2'] = o['tx2'] + 'X'
        else:
            tx['tx2'] = tx['tx2'] + 'X'
        print('TAMPER: appended X to tx2 on the %s side of %s' % (args.tamper, c['name']))

    used = {v.id: 0 for v in variances.ALL}
    bad, total, diffs = [], 0, 0
    for c, tx, o in rows:
        for f in FIELDS:
            total += 1
            if tx[f] == o[f]:
                continue
            diffs += 1
            hit = [v for v in variances.ALL if v.applies(c, f, tx, o)]
            if hit:
                used[hit[0].id] += 1
            else:
                bad.append((c['name'], f, tx[f], o[f]))
    print('port sha256 %s' % sha)
    print('cases %d, boxes compared %d, differing %d' % (len(cases), total, diffs))
    print('explained by a candidate variance:')
    for v in variances.ALL:
        print('  %-5s %6d  %s  [%s]' % (v.id, used[v.id], v.title, v.ref))
    if args.dump:
        with open(args.dump, 'w') as f:
            for b in bad:
                f.write('\t'.join(b) + '\n')
    if bad:
        print('\nFAIL: %d differences with no candidate variance (first 40):' % len(bad))
        for b in bad[:40]:
            print('  %-44s %s  port=%r ours=%r' % b)
        sys.exit(1)
    unused = [v.id for v in variances.ALL if used[v.id] == 0 and not args.only]
    if unused:
        print('\nFAIL: candidate variances that explain nothing: %s' % ', '.join(unused))
        sys.exit(1)
    print('\nPASS: every difference is a listed candidate variance')


if __name__ == '__main__':
    main()
