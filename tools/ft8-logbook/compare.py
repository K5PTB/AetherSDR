#!/usr/bin/env python3
"""Runs WSJT-X's own logbook code (the oracle) and ours (ft8_logbook_driver) on the same qsos.json and lists every
difference. Exit 0 only when everything is equal; a missing output is a failure.

  compare.py [--oracle PATH] [--driver PATH] [--input qsos.json] [--out DIR] [--tamper]

--tamper is the falsification run: one byte of our ADIF output is changed before comparing, and the run must FAIL.
Loopback only: the local stub (http_stub.py) is the Cloudlog server and the eQSL proxy."""
import argparse, json, os, subprocess, sys, time, urllib.parse

HERE = os.path.dirname(os.path.abspath(__file__))
ORACLE = os.path.expanduser("~/ft8-jt9-probe/wsjtx-oracle/build/wsjtx_logbook_oracle")
DRIVER = os.path.expanduser("~/AetherSDR/build/ft8_logbook_driver")
fails = []     # single-line problems (missing output, exit codes)
ORACLE_ADIF = {}   # WSJT-X QSOToADIF output by QSO index: what its uploads were meant to carry
accepted = {}  # reason -> [QSO index]: reviewed variances, each tied to a WSJT-X file:line
groups = {}    # (name, field, differing fragment WSJT-X, differing fragment ours) -> [(index, label, full x, full y)]
notes = []


def mindiff(x, y, ctx=14):
    """The differing middle of two strings with a little context, so a difference repeated in many QSOs groups."""
    x, y = str(x), str(y)
    p = 0
    while p < min(len(x), len(y)) and x[p] == y[p]:
        p += 1
    e = 0
    while e < min(len(x), len(y)) - p and x[len(x) - 1 - e] == y[len(y) - 1 - e]:
        e += 1
    return x[max(0, p - ctx):len(x) - e + ctx if e else len(x)], y[max(0, p - ctx):len(y) - e + ctx if e else len(y)]


def add_diff(name, field, i, label, x, y, coarse=False):
    fx, fy = ("(bytes differ, same meaning)", "") if coarse else mindiff(x, y)
    groups.setdefault((name, field, fx, fy), []).append((i, label, x, y))


def run(cmd):
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=300)
    lines = []
    for l in p.stdout.splitlines():
        try:
            lines.append(json.loads(l))
        except ValueError:
            pass
    return p.returncode, lines, p.stderr


def start_stub(path):
    p = subprocess.Popen([sys.executable, os.path.join(HERE, "http_stub.py"), "0", path], stdout=subprocess.PIPE, text=True)
    return p, int(p.stdout.readline().split()[1])


def stop_stub(p, port):
    try:
        import urllib.request
        urllib.request.urlopen("http://127.0.0.1:%d/__quit" % port, timeout=3).read()
    except Exception:
        p.terminate()
    p.wait(timeout=5)


def report(name, qsos, a, b, key, tamper=False):
    """a = oracle records, b = ours, both keyed by 'i'."""
    ok = True
    n = 0
    for i in sorted(set(a) | set(b)):
        n += 1
        if i not in a or i not in b:
            fails.append("%s #%d: output missing (%s)" % (name, i, "oracle" if i not in a else "driver"))
            ok = False
            continue
        if a[i].get(key) != b[i].get(key):
            ok = False
            q = qsos[i]
            add_diff(name, key, i, "%s %s %s xs=%r xr=%r" % (q["call"], q["mode"], q["specOp"], q["xSent"], q["xRcvd"]),
                     a[i].get(key), b[i].get(key))
    print("%-9s %d compared, %s" % (name, n, "all equal" if ok else "DIFFERENCES"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--oracle", default=ORACLE)
    ap.add_argument("--driver", default=DRIVER)
    ap.add_argument("--input", default=os.path.join(HERE, "qsos.json"))
    ap.add_argument("--out", default=os.path.expanduser("~/ft8-jt9-probe/e2e-results/logbook"))
    ap.add_argument("--tamper", action="store_true", help="falsification: change one byte of our ADIF output")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    doc = json.load(open(args.input))
    qsos = doc["qsos"]
    for exe in (args.oracle, args.driver):
        if not os.path.exists(exe):
            print("missing program:", exe)
            return 1

    def both(mode, extra_o, extra_d):
        ro = run([args.oracle, mode, args.input] + extra_o)
        rd = run([args.driver, mode, args.input] + extra_d)
        for who, r in (("oracle", ro), ("driver", rd)):
            json.dump(r[1], open(os.path.join(args.out, "%s-%s.json" % (mode, who)), "w"), indent=1)
            if r[0] != 0:
                fails.append("%s %s exited %d: %s" % (mode, who, r[0], r[2].strip()))
        return ro[1], rd[1]

    # adif
    o, d = both("adif", [], [])
    if args.tamper and d:
        d[0]["adif"] = d[0]["adif"].replace("<call:", "<cal1:", 1)
        print("TAMPER: changed one byte of our adif #0")
    report("adif", qsos, {r["i"]: r for r in o if "adif" in r}, {r["i"]: r for r in d if "adif" in r}, "adif")
    ORACLE_ADIF.update({r["i"]: r["adif"] for r in o if "adif" in r})

    # cabrillo
    o, d = both("cabrillo", [], [])
    oi = {r["i"]: r for r in o if "i" in r}
    di = {r["i"]: r for r in d if "i" in r}
    report("cabrillo-add", qsos, {i: {"added": r["added"]} for i, r in oi.items()}, {i: {"added": r["added"]} for i, r in di.items()}, "added")
    oe = next((r for r in o if "export" in r), None)
    de = next((r for r in d if "export" in r), None)
    if not oe or not de:
        fails.append("cabrillo: export output missing")
    else:
        ol, dl = oe["export"].splitlines(), de["export"].splitlines()
        bad = [(k, x, y) for k, (x, y) in enumerate(zip(ol, dl)) if x != y]
        if len(ol) != len(dl):
            fails.append("cabrillo export: %d lines (WSJT-X) vs %d (ours)" % (len(ol), len(dl)))
        for k, x, y in bad:
            add_diff("cabrillo", "export line", k, "", x, y)
        print("%-9s %d QSO lines compared, %s" % ("cabrillo", len(ol), "all equal" if not bad and len(ol) == len(dl) else "DIFFERENCES"))
    dupes = {i: r["dupe"] for i, r in oi.items() if "dupe" in r}
    notes.append("cabrillo dupe(): WSJT-X says dupe for QSOs %s; Ft8CabrilloLog has no dupe(), nothing to compare (WSJT-X 3.0.2 never calls CabrilloLog::dupe either)"
                 % [i for i, v in dupes.items() if v])

    # cloudlog
    rec = os.path.join(args.out, "cloudlog-requests-%s.jsonl")
    reqs = {}
    for who in ("oracle", "driver"):
        p, port = start_stub(rec % who)
        try:
            r = run([args.oracle if who == "oracle" else args.driver, "cloudlog", args.input, "http://127.0.0.1:%d" % port])
            time.sleep(0.3)
        finally:
            stop_stub(p, port)
        if r[0] != 0:
            fails.append("cloudlog %s exited %d: %s" % (who, r[0], r[2].strip()))
        reqs[who] = [json.loads(l) for l in open(rec % who)]
    if args.tamper and reqs["driver"]:
        r0 = next(r for r in reqs["driver"] if r["path"].endswith("/api/qso"))
        r0["body"] = r0["body"].replace('"station_profile_id":"7"', '"station_profile_id":"8"', 1)
        print("TAMPER: changed our Cloudlog station id in the first request")
    cmp_requests("cloudlog", qsos, reqs["oracle"], reqs["driver"], lambda r: r["path"].endswith("/api/qso"), cloud_view)

    # eqsl
    for who in ("oracle", "driver"):
        p, port = start_stub(rec.replace("cloudlog", "eqsl") % who)
        try:
            r = run([args.oracle if who == "oracle" else args.driver, "eqsl", args.input, str(port)])
            time.sleep(0.3)
        finally:
            stop_stub(p, port)
        if r[0] != 0:
            fails.append("eqsl %s exited %d: %s" % (who, r[0], r[2].strip()))
        reqs["e" + who] = [json.loads(l) for l in open(rec.replace("cloudlog", "eqsl") % who)]
    o = [r for r in reqs["eoracle"] if r["path"] == "/qslcard/importADIF.cfm"]
    if len(o) != len(qsos):
        fails.append("eqsl oracle: %d eQSL requests for %d QSOs" % (len(o), len(qsos)))
    if any("eqsl.cc" not in r["abs"] for r in o):
        fails.append("eqsl oracle: a request did not carry the absolute eqsl.cc URL")
    if args.tamper:
        e = [r for r in reqs["edriver"] if r["path"] == "/qslcard/importADIF.cfm"]
        if len(e) > 1:
            e[1]["query"] = e[1]["query"].replace("RST_SENT", "RST_SENX", 1)
            print("TAMPER: changed a tag in our second eQSL request")
    cmp_requests("eqsl", qsos, reqs["eoracle"], reqs["edriver"], lambda r: r["path"] == "/qslcard/importADIF.cfm", eqsl_view)

    for n in notes:
        print("NOTE:", n)
    for why, idx in accepted.items():
        print("ACCEPTED VARIANCE (%d QSO(s)): %s" % (len(idx), why))
    if fails or groups:
        print("\n%d problem(s), %d group(s) of differences:" % (len(fails), len(groups)))
        for f in fails:
            print(" - PROBLEM:", f)
        for (name, field, fx, fy), items in groups.items():
            idx = [i for i, *_ in items]
            print(" - %s / %s: %d QSO(s) %s\n     WSJT-X: ...%s...\n     ours:   ...%s...\n     first: #%d %s" % (
                name, field, len(items), idx if len(idx) <= 12 else idx[:12] + ["..."], fx, fy, items[0][0], items[0][1]))
            if len(items) == 1 or fx.startswith("(bytes") or name in ("adif", "cabrillo", "cabrillo-add"):
                print("     full WSJT-X: %s\n     full ours:   %s" % (items[0][2], items[0][3]))
        return 1
    print("\nALL EQUAL")
    return 0


def cloud_view(r):
    """(primary, secondary): the JSON the server would parse, then the bytes that carry it."""
    try:
        body = json.loads(r["body"])
    except ValueError:
        body = "INVALID JSON: " + r["body"]
    return ({"method": r["method"], "path": r["path"], "content_type": r["content_type"], "json": body},
            {"body bytes": r["body"]})


def eqsl_view(r):
    q = urllib.parse.parse_qs(r["query"], keep_blank_values=True)
    return ({"method": r["method"], "path": r["path"], "ADIFdata (decoded)": q.get("ADIFdata", [None])[0]},
            {"query bytes": r["query"]})


def accepted_variance(name, i, px, py, sx, sy):
    """A difference reviewed and accepted (2026-12-11), or None. Each is judged against what WSJT-X MEANT to send:
    its own QSOToADIF record for that QSO (ORACLE_ADIF), so a WSJT-X encoding fault is never copied, and anything
    else that differs still fails."""
    keys = [k for k in px if k not in ("json", "ADIFdata (decoded)")]
    if any(px[k] != py[k] for k in keys):
        return None
    if name == "cloudlog":
        jx, jy = px["json"], py["json"]
        if not isinstance(jy, dict) or i not in ORACLE_ADIF:
            return None
        if jy.get("string") != ORACLE_ADIF[i] + "<eor>" or jy.get("type") != "adif":
            return None
        if isinstance(jx, dict):
            rest = lambda j: {k: v for k, v in j.items() if k != "string"}
            if rest(jx) != rest(jy):
                return None
            if jx == jy:
                return "cloudlog: the same JSON with its keys in another order (QJsonObject sorts them; Cloudlog.cpp:50-56 writes key, station_profile_id, type, string)"
            if "\ufffd" in jx.get("string", ""):
                return "cloudlog: WSJT-X adds the Latin-1 ADIF bytes to a QString as UTF-8 (Cloudlog.cpp:50-56), so a non-ASCII character arrives as U+FFFD; ours sends the record intact"
            return None
        if str(jx).startswith("INVALID JSON"):
            return "cloudlog: WSJT-X pastes the record into the JSON unescaped (Cloudlog.cpp:50-56), invalid JSON when it holds a quote or backslash; ours escapes it"
        return None
    if name == "eqsl":
        ax, ay = px["ADIFdata (decoded)"], py["ADIFdata (decoded)"]
        if ay is None or ax is None:
            return None
        ay = ay.replace("<PROGRAMID:9>AetherSDR<EOH>", "<PROGRAMID:4>JTDX<EOH>", 1)
        programid = "eqsl: PROGRAMID names this program, AetherSDR (WSJT-X sends JTDX, eqsl.cpp:42)"
        if ay == ax:
            return programid
        # What WSJT-X built before its query encoding: its query read literally ('+' stays '+').
        raw = dict(kv.split("=", 1) for kv in sx["query bytes"].split("&") if "=" in kv).get("ADIFdata")
        if raw is not None and ay == urllib.parse.unquote(raw) and "+" in ay:
            return programid + "; and WSJT-X leaves '+' unescaped in the query (eqsl.cpp:89-92), so the server reads a space; ours escapes it"
        return None
    return None


def cmp_requests(name, qsos, ro, rd, keep, view):
    ro = [r for r in ro if keep(r)]
    rd = [r for r in rd if keep(r)]
    if len(ro) != len(rd):
        fails.append("%s: %d requests (WSJT-X) vs %d (ours)" % (name, len(ro), len(rd)))
    bad = 0
    for i, (x, y) in enumerate(zip(ro, rd)):
        (px, sx), (py, sy) = view(x), view(y)
        label = qsos[i]["call"]
        why = accepted_variance(name, i, px, py, sx, sy)
        if why:
            accepted.setdefault(why, []).append(i)
            continue
        diffs = [(k, px[k], py[k], False) for k in px if px[k] != py[k]]
        if not diffs:                      # same meaning: are the bytes the same too?
            diffs = [(k, sx[k], sy[k], True) for k in sx if sx[k] != sy[k]]
        for k, vx, vy, coarse in diffs:
            add_diff(name, k, i, label, vx, vy, coarse)
        bad += bool(diffs)
    print("%-9s %d requests compared, %s" % (name, min(len(ro), len(rd)), "all equal" if not bad and len(ro) == len(rd) else "%d QSO(s) differ" % bad))


if __name__ == "__main__":
    sys.exit(main())
