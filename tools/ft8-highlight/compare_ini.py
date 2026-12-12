#!/usr/bin/env python3
"""WSJT-X.ini binary values (E2E-TEST-PLAN "Import from WSJT-X"): decodes DecodeHighlighting, the frequency list and stations
of every configuration of a COPY of WSJT-X.ini with WSJT-X's own types (the oracle, built from ~/wsjtx unchanged), and with our
importer (ft8_ini_driver: Ft8WsjtxImport::scan + apply on a default config), and compares item by item.

Any difference fails, unless listed in VARIANCES as a candidate variance with its file:line. Prints nothing of the file but
these three values, and labels the configurations "current", "alt1", ...

  compare_ini.py [--ini COPY] [--oracle P] [--driver P] [--out DIR] [--tamper] [--without Vn]

The copy is made once, from the user's file, to --ini (default: <out>/ini/WSJT-X.ini) when it is not there yet; nothing is
ever written to the original."""
import argparse, collections, json, os, shutil, subprocess, sys

ORACLE = os.path.expanduser("~/ft8-jt9-probe/wsjtx-oracle/build/wsjtx_logbook_oracle")
DRIVER = os.path.expanduser("~/AetherSDR/build/ft8_ini_driver")
OUT = os.path.expanduser("~/ft8-jt9-probe/e2e-results/highlight")
ORIGINAL = os.path.expanduser("~/Library/Preferences/WSJT-X.ini")
KEYS = {"CQ in message": "cq", "My Call in message": "myCall", "Transmitted message": "tx", "New DXCC": "dxcc",
        "New DXCC on Band": "dxccBand", "New Grid": "grid", "New Grid on Band": "gridBand", "New Call": "call",
        "New Call on Band": "callBand", "New Continent": "continent", "New Continent on Band": "continentBand",
        "New CQ Zone": "cqZone", "New CQ Zone on Band": "cqZoneBand", "New ITU Zone": "ituZone",
        "New ITU Zone on Band": "ituZoneBand", "LoTW User": "lotw"}
DEFAULT_COLOUR = {   # DecodeHighlightingModel.cpp:26-43: what a rule has when WSJT-X's value has no colour at all
}
THIS_TOOL = ("FT8", "FT4", "All")
WITHOUT = []


def run(cmd):
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=600)
    rows = []
    for l in p.stdout.splitlines():
        try:
            rows.append(json.loads(l))
        except ValueError:
            pass
    return p.returncode, rows, p.stderr


def freq_key(i):
    return (i["hz"], i["mode"], i["region"], i["description"], i["source"], i["start"], i["end"], bool(i["preferred"]))


def compare_one(label, ini, args, diffs, counts):
    """Runs both programs on `ini`; returns 1 on a problem."""
    ro, rd = run([args.oracle, "ini", ini]), run([args.driver, ini])
    for who, r in (("oracle", ro), ("driver", rd)):
        with open(os.path.join(args.out, "ini-%s-%s.jsonl" % (label, who)), "w") as f:
            f.writelines(json.dumps(x) + "\n" for x in r[1])
        if r[0] != 0:
            print("PROBLEM: %s exited %d: %s" % (who, r[0], r[2].strip()[-200:]))
            return 1
    o = {r["configuration"]: r for r in ro[1]}
    d = {r["configuration"]: r for r in rd[1]}
    if args.tamper:
        d["current"]["rules"][-1]["enabled"] = not d["current"]["rules"][-1]["enabled"]
        print("TAMPER: our last rule of 'current' toggled")

    def note(vid, what, cfg, detail):
        if vid and vid.split()[0] in WITHOUT:
            vid = None
        diffs.setdefault((vid, what), []).append((label + "/" + cfg, detail))

    if set(o) != set(d):
        print("PROBLEM: configurations differ", sorted(o), sorted(d))
        return 1
    for cfg in o:
        wo, wd = o[cfg], d[cfg]
        # --- highlighting: WSJT-X's 16 items in WSJT-X's order; ours has its own 8 extra rules in front
        theirs = [(KEYS[i["type"]], i["enabled"], i["bg"] or i["fg"], i["bg"], i["fg"]) for i in wo["highlighting"]["items"]]
        mine = [(r["key"], r["enabled"], r["color"]) for r in wd["rules"] if r["key"] in {t[0] for t in theirs}]
        counts["rules"] += len(theirs)
        if [m[0] for m in mine] != [t[0] for t in theirs]:
            note(None, "rule order", cfg, {"WSJT-X": [t[0] for t in theirs], "ours": [m[0] for m in mine]})
        mine_by = {m[0]: m for m in mine}
        for pos, t in enumerate(theirs):
            m = mine_by.get(t[0])
            if m is None:
                note(None, "rule missing", cfg, {"rule": t[0]})
                continue
            if m[1] != t[1]:
                note(None, "rule enabled", cfg, {"rule": t[0], "WSJT-X": t[1], "ours": m[1]})
            if t[2]:
                if m[2].lower() != t[2].lower():
                    note(None, "rule colour", cfg, {"rule": t[0], "WSJT-X bg/fg": [t[3], t[4]], "ours": m[2]})
                elif t[3] and t[4]:
                    note("I1 a rule with both a background and a foreground keeps only the background", "rule colour pair", cfg,
                         {"rule": t[0], "WSJT-X bg/fg": [t[3], t[4]], "ours": m[2]})
        # --- frequencies: the FT8 / FT4 / All rows (the rows this tool takes), as a set
        tf = sorted(freq_key(i) for i in wo["frequencies"]["items"] if i["mode"] in THIS_TOOL)
        regions = {"All": 0, "Region 1": 1, "Region 2": 2, "Region 3": 3}
        mf = sorted(freq_key(dict(i, region=[k for k, v in regions.items() if v == i["region"]][0])) for i in wd["frequencies"] if i["mode"] in THIS_TOOL)
        counts["frequency rows"] += len(tf)
        if tf != mf:
            only_t = [x for x in tf if x not in mf]
            only_m = [x for x in mf if x not in tf]
            qo100 = bool(only_t) and not only_m and all(x[3].startswith("QO-100") for x in only_t)
            note("I2 the built-in frequency list lacks WSJT-X's two QO-100 'All' rows" if qo100 else None, "frequency rows", cfg,
                 {"WSJT-X rows": len(tf), "ours": len(mf), "only in WSJT-X": only_t[:3], "only in ours": only_m[:3]})
        # --- stations
        ts = sorted((s["band"], s["offset"], s["antenna"]) for s in wo["stations"]["items"])
        ms = sorted((s["band"], s["offset"], s["antenna"]) for s in wd["stations"])
        counts["stations"] += len(ts)
        if ts != ms:
            note(None, "stations", cfg, {"WSJT-X": ts, "ours": ms})
        # --- readable?
        for r in wd["rows"]:
            if not r["readable"]:
                note(None, "row unreadable", cfg, {"id": r["id"]})
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ini")
    ap.add_argument("--oracle", default=ORACLE)
    ap.add_argument("--driver", default=DRIVER)
    ap.add_argument("--out", default=OUT)
    ap.add_argument("--tamper", action="store_true", help="falsification: change one value of our output")
    ap.add_argument("--without", action="append", default=[], help="falsification: do not accept this variance")
    args = ap.parse_args()
    WITHOUT.extend(args.without)
    ini = args.ini or os.path.join(args.out, "ini", "WSJT-X.ini")
    made_copy = False
    if not os.path.exists(ini):
        os.makedirs(os.path.dirname(ini), exist_ok=True)
        shutil.copyfile(ORIGINAL, ini)
        os.chmod(ini, 0o600)
        made_copy = True
    try:
        return compare_all(args, ini)
    finally:
        if made_copy:
            os.remove(ini)      # the copy holds the user's whole file: keep it only for the run


def compare_all(args, ini):
    for exe in (args.oracle, args.driver):
        if not os.path.exists(exe):
            print("missing:", exe)
            return 1
    synthetic = os.path.join(args.out, "ini", "synthetic.ini")      # written by WSJT-X's own types, non-default content
    r = subprocess.run([args.oracle, "ini-make", synthetic], capture_output=True, text=True)
    if r.returncode != 0:
        print("PROBLEM: ini-make exited %d: %s" % (r.returncode, r.stderr.strip()[-200:]))
        return 1
    diffs = collections.OrderedDict()      # (variance or None, what) -> [(config, detail)]
    counts = collections.Counter()
    for label, path in (("user", ini), ("synthetic", synthetic)):
        if compare_one(label, path, args, diffs, counts):
            return 1
    print("compared: %s" % ", ".join("%d %s" % (v, k) for k, v in counts.items()))
    bad = 0
    for (vid, what), items in diffs.items():
        if vid is None:
            bad += len(items)
        print("\n[%s] %s: %d" % ("UNEXPLAINED" if vid is None else "candidate variance " + vid, what, len(items)))
        for cfg, det in items[:3]:
            print("   %s %s" % (cfg, json.dumps(det, ensure_ascii=False)))
    print("\nCandidate variances (the lead decides):")
    print(" - I1: WSJT-X's rule has a foreground and a background (scheme 2); ours keeps one colour per rule, the background, "
          "else the foreground (models/Ft8PocConfig.h:108-114; models/Ft8WsjtxImport.cpp highlightColour). "
          "WSJT-X draws both (models/DecodeHighlightingModel.cpp:44-61, widgets/displaytext.cpp:118-145).")
    print(" - I2: when a configuration stores no frequency list WSJT-X uses its built-in one, which has two 'All'-mode rows, QO-100 "
          "Uplink 2400.040 MHz and Downlink 10489.540 MHz (models/FrequencyList.cpp:367, :382); ours does not have them "
          "(models/Ft8FrequencyList.cpp defaults()).")
    if bad:
        print("\nFAIL: %d unexplained difference(s)" % bad)
        return 1
    print("\nOK: no unexplained difference")
    return 0


if __name__ == "__main__":
    sys.exit(main())
