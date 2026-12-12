#!/usr/bin/env python3
"""Compare the real FT8 window's decode filters with the independent WSJT-X port.

  python3 tools/ft8-filters/compare.py --driver build/ft8_filters_driver

Per (case, decode line) the port says which of band / rx / act / ignored hold
(wsjtx_filters_port.py, frozen: see FROZEN.sha256) and the driver says the same
for the window.  ANY difference fails unless a candidate variance in
variances.py explains it (each cites the WSJT-X file:line and is a predicate
over the case and the line).  Exit 0 only when every difference is explained
and every variance used is accounted for.

  --tamper ours|port   flip one verdict on a side: the run must FAIL (exit 1)
  --report FILE        write the per-variance table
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
# The window runs with every network access but loopback refused by the OS.
SANDBOX_PROFILE = ('(version 1)(allow default)(deny network*)(allow network* (local ip "localhost:*"))'
                   '(allow network* (remote ip "localhost:*"))(allow network* (remote unix-socket))(allow network* (local unix-socket))')
FIELDS = ('band', 'rx', 'act', 'ignored')


def sha256(path):
    return hashlib.sha256(open(path, 'rb').read()).hexdigest()


def load_port():
    path = os.path.join(HERE, 'wsjtx_filters_port.py')
    frozen = {}
    for l in open(os.path.join(HERE, 'FROZEN.sha256')):
        h, name = l.split()
        frozen[name] = h
    got = sha256(path)
    if got != frozen['wsjtx_filters_port.py']:
        sys.exit('FAIL: wsjtx_filters_port.py (%s) is not the frozen port (%s)' % (got, frozen['wsjtx_filters_port.py']))
    spec = importlib.util.spec_from_file_location('wsjtx_filters_port', path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod, got


def run_driver(driver, doc, workdir):
    path = os.path.join(workdir, 'input.json')
    json.dump(doc, open(path, 'w'))
    cmd = [driver, path]
    if os.path.exists(SANDBOX):
        cmd = [SANDBOX, '-p', SANDBOX_PROFILE] + cmd
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=7200)
    rows = []
    for l in p.stdout.splitlines():
        try:
            rows.append(json.loads(l))
        except ValueError:
            pass
    if p.returncode != 0:
        sys.stderr.write(p.stderr[-2000:])
        sys.exit('FAIL: driver exit %d' % p.returncode)
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--driver', required=True)
    ap.add_argument('--tamper', choices=['ours', 'port'])
    ap.add_argument('--report')
    ap.add_argument('--dump', help='write every unexplained difference as TSV')
    ap.add_argument('--only', help='run only cases whose name contains this')
    args = ap.parse_args()

    port, port_sha = load_port()
    doc, port_cases, adif, lines = make_cases.build()
    if args.only:
        keep = [i for i, c in enumerate(doc['cases']) if args.only in c['name']]
        doc['cases'] = [doc['cases'][i] for i in keep]
        port_cases = [port_cases[i] for i in keep]
    work = tempfile.mkdtemp(prefix='ft8-filters-')
    adif_path = os.path.join(work, 'worked.adi')
    open(adif_path, 'w').write(adif)
    doc['adif'] = adif_path

    cty = port.AD1CCty(make_cases.CTY)
    wb = port.WorkedBefore(adif_path, cty)
    variances.CTX.update(port=port, cty=cty, wb=wb)

    ours_rows = run_driver(args.driver, doc, work)
    ours = {}
    for r in ours_rows:
        if 'case' in r:
            ours[(r['case'], r['i'])] = r
    qsos = [r for r in ours_rows if 'qsos' in r]

    results = []                       # (case, i, line, cfg, port_result, ours_row)
    for (name, cfg), case in zip(port_cases, doc['cases']):
        for i, line in enumerate(case['lines']):
            pr = port.process_decode(line, cfg, cty, wb)
            o = ours.get((name, i))
            if o is None:
                sys.exit('FAIL: the driver gave no row for %s #%d' % (name, i))
            results.append((name, i, line, cfg, pr, o))

    if args.tamper:                    # flip the first verdict that no variance explains, on the chosen side
        for k, (name, i, line, cfg, pr, o) in enumerate(results):
            if not any(v.applies(name, cfg, line, pr, o, 'band') for v in variances.ALL):
                if args.tamper == 'ours':
                    o = dict(o)
                    o['band'] = not o['band']
                    results[k] = (name, i, line, cfg, pr, o)
                else:
                    pr.band = not pr.band
                print('TAMPER: flipped band on the %s side of %s #%d: %s' % (args.tamper, name, i, line))
                break

    total = 0
    unexplained = []
    used = {v.id: 0 for v in variances.ALL}
    undefined = 0
    for name, i, line, cfg, pr, o in results:
        for f in FIELDS:
            total += 1
            a = bool(getattr(pr, f))
            b = bool(o[f])
            if pr.dropped and f in ('band', 'rx', 'act', 'ignored') and not a and not b:
                continue
            if a == b:
                continue
            hit = [v for v in variances.ALL if v.applies(name, cfg, line, pr, o, f)]
            if hit:
                for v in hit:
                    used[v.id] += 1
            else:
                unexplained.append((name, i, line, f, a, b, pr.notes))
        if pr.notes:
            undefined += 1

    cases = len(port_cases)
    print('qsos in the window log: %s' % (qsos[0]['qsos'] if qsos else '?'))
    print('port sha256 %s' % port_sha)
    print('cases %d, lines per case %d, verdicts compared %d' % (cases, len(lines), total))
    print('lines where WSJT-X is undefined behaviour (notes): %d' % undefined)
    print('\nexplained by a candidate variance:')
    for v in variances.ALL:
        print('  %-5s %6d  %s  [%s]' % (v.id, used[v.id], v.title, v.ref))
    if args.report:
        with open(args.report, 'w') as f:
            for v in variances.ALL:
                f.write('%s\t%d\t%s\t%s\n' % (v.id, used[v.id], v.ref, v.title))
    if args.dump:
        with open(args.dump, 'w') as f:
            for u in unexplained:
                f.write('\t'.join([u[0], str(u[1]), u[3], str(int(u[4])), str(int(u[5])), u[2], ';'.join(u[6])]) + '\n')
    if unexplained:
        print('\nFAIL: %d differences with no candidate variance (first 40):' % len(unexplained))
        for u in unexplained[:40]:
            print('  case %-28s #%-4d %-5s port=%d ours=%d  %s %s' % (u[0], u[1], u[3], u[4], u[5], u[2][24:], u[6]))
        sys.exit(1)
    unused = [v.id for v in variances.ALL if used[v.id] == 0 and not args.only]
    if unused:
        print('\nFAIL: candidate variances that explain nothing (remove them): %s' % ', '.join(unused))
        sys.exit(1)
    print('\nPASS: every difference is a listed candidate variance')


if __name__ == '__main__':
    main()
