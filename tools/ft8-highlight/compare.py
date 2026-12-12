#!/usr/bin/env python3
"""Highlight comparison (E2E-TEST-PLAN "Highlight rules"). Runs WSJT-X's own DisplayText (the oracle, built from
~/wsjtx unchanged) and our FT8 window (ft8_highlight_driver) on the same decode lines, rules, My Call/Grid, cty.dat, ADIF
log and LoTW list, for three rule sets (WSJT-X's default scheme 1, scheme 1 with LoTW enabled, and a reordered set with
several rules disabled), and compares per decode: the message text, the rule that decided the colour, and the appended
country / zone / continent text.

Any difference fails, unless it is listed in VARIANCES below as a candidate variance with its WSJT-X and our file:line;
those are printed (counts and examples) but do not fail. The lead decides which to accept.

  compare.py [--oracle P] [--driver P] [--out DIR] [--real TSV] [--cty FILE] [--tamper]

--tamper is a falsification run: our reported rule of one decode is changed before comparing; the run must FAIL.
--without V7 is another: that candidate variance is not accepted, so its decodes show as unexplained and the run must FAIL."""
import argparse, collections, json, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import inputs  # noqa: E402

ORACLE = os.path.expanduser("~/ft8-jt9-probe/wsjtx-oracle/build/wsjtx_logbook_oracle")
DRIVER = os.path.expanduser("~/AetherSDR/build/ft8_highlight_driver")
REAL = os.path.expanduser("~/ft8-jt9-probe/e2e-results/parity/ours-diskdat.tsv")
CTY = os.path.expanduser("~/AetherSDR/resources/cty.dat")
KEY = {"CQ": "cq", "MyCall": "myCall", "Tx": "tx", "DXCC": "dxcc", "DXCCBand": "dxccBand", "Grid": "grid", "GridBand": "gridBand",
       "Call": "call", "CallBand": "callBand", "Continent": "continent", "ContinentBand": "continentBand", "CQZone": "cqZone",
       "CQZoneBand": "cqZoneBand", "ITUZone": "ituZone", "ITUZoneBand": "ituZoneBand", "LotW": "lotw"}
SANDBOX = "/usr/bin/sandbox-exec"
# The window runs with every network access but loopback refused by the OS (a connect to anything else fails at once).
SANDBOX_PROFILE = ('(version 1)(allow default)(deny network*)(allow network* (local ip "localhost:*"))'
                   '(allow network* (remote ip "localhost:*"))(allow network* (remote unix-socket))(allow network* (local unix-socket))')
DEFAULT_SCHEME1 = [("MyCall", "#ff6666", None), ("Continent", "#ff0063", None), ("ContinentBand", "#ff99c2", None), ("CQZone", "#ffbf00", None),
                   ("CQZoneBand", "#ffe499", None), ("ITUZone", "#a6ff00", None), ("ITUZoneBand", "#ddff99", None), ("DXCC", "#ff00ff", None),
                   ("DXCCBand", "#ffaaff", None), ("Grid", "#ff8000", None), ("GridBand", "#ffcc99", None), ("Call", "#00ffff", None),
                   ("CallBand", "#99ffff", None), ("LotW", None, "#990000"), ("CQ", "#66ff66", None), ("Tx", "#ffff00", None)]


def run(cmd, sandbox=False):
    if sandbox and os.path.exists(SANDBOX):
        cmd = [SANDBOX, "-p", SANDBOX_PROFILE] + cmd
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=1800)
    rows = []
    for l in p.stdout.splitlines():
        try:
            rows.append(json.loads(l))
        except ValueError:
            pass
    return p.returncode, rows, p.stderr


def colour_maps(rules):
    """background colour -> type and foreground colour -> type, for the rule list the oracle was given."""
    items = DEFAULT_SCHEME1 if rules == "scheme1" else [(r["type"], r["bg"], r["fg"]) for r in rules]
    return {b: t for t, b, f in items if b}, {f: t for t, b, f in items if f}


class Diff:
    def __init__(self, setname, case, i, kind, detail, o, d, sw, cty_overrides):
        self.set, self.case, self.i, self.kind, self.detail, self.o, self.d, self.sw = setname, case, i, kind, detail, o, d, sw
        self.cty_overrides = cty_overrides

    @property
    def line(self):
        return self.o["line"][24:].strip()

    @property
    def words(self):
        return self.line.split()

    def sender(self):
        """The call WSJT-X judges (DecodedText::deCallAndGrid): the second word of a standard message, else the first after CQ."""
        w = [x.strip("<>") for x in self.words]
        if len(w) >= 3 and w[0] == "CQ" and len(w[1]) <= 3 and not re.search(r"\d", w[1]) and len(w) >= 4:
            return w[2]                         # directional CQ (CQ DX call grid)
        return w[1] if len(w) >= 2 else ""


# Which cty.dat calls carry a "(cq)" or "[itu]" zone override, as exact "=CALL(..)" tokens.
def cty_zone_overrides(path):
    text = open(path, encoding="latin-1").read().replace("\r", "")
    return set(m.group(1) for m in re.finditer(r"=([A-Z0-9/]+)(?:\(\d+\))?(?:\[\d+\])?(?=[,;])", text) if re.search(
        r"=%s(?:\(\d+\)|\[\d+\])" % re.escape(m.group(1)), text))


def analyse(setname, rules, orows, drows, cases, cty_overrides):
    bgmap, fgmap = colour_maps(rules)
    odict = {(r["case"], r["i"]): r for r in orows if "case" in r}
    ddict = {(r["case"], r["i"]): r for r in drows if "case" in r}
    sw = {c["name"]: c.get("switches", {}) for c in cases}
    n = 0
    diffs = []
    for k in sorted(set(odict) | set(ddict), key=lambda x: ([c["name"] for c in cases].index(x[0]), x[1])):
        n += 1
        o, d = odict.get(k), ddict.get(k)
        mk = lambda kind, detail: Diff(setname, k[0], k[1], kind, detail, o, d, sw.get(k[0], {}), cty_overrides)
        if not o or not d:
            diffs.append(Diff(setname, k[0], k[1], "missing", {"oracle": bool(o), "driver": bool(d)}, o or d, d or o, sw.get(k[0], {}), cty_overrides))
            continue
        if " ".join(o["text"][24:].split()) != " ".join(d["text"].split()):
            diffs.append(mk("text", {"oracle": o["text"][24:].strip(), "ours": d["text"]}))
        obg, ofg = bgmap.get(o["bg"]) if o["bg"] else None, fgmap.get(o["fg"]) if o["fg"] else None
        if (o["bg"] and obg is None) or (o["fg"] and ofg is None):
            diffs.append(mk("colour", {"oracle bg": o["bg"], "oracle fg": o["fg"], "note": "not a colour of any rule"}))
        cands = {KEY[x] for x in (obg, ofg) if x}
        ours = d["key"] or None
        info = {"oracle bg rule": obg, "oracle fg rule": ofg, "ours rule": ours, "line": o["line"][24:].strip()}
        if len(cands) == 2 and ours in cands:
            diffs.append(mk("composed", info))   # WSJT-X draws one rule's background with another's foreground
        elif cands != ({ours} if ours else set()):
            info["oracle rule"] = next(iter(cands)) if len(cands) == 1 else sorted(cands)
            diffs.append(mk("rule", info))
        oapp = o["appended"].strip()
        if oapp != d["country"].strip():
            diffs.append(mk("appended", {"oracle": oapp, "ours": d["country"], "oracle rules": sorted(cands), "line": o["line"][24:].strip()}))
    return n, diffs


# ---- candidate variances ---------------------------------------------------------------------------------------
# WSJT-X's replace chain over a country name (displaytext.cpp:370-398, 441-466): used only to ATTRIBUTE a difference to
# "ours does not abbreviate", never to produce the expected value.
def wsjtx_abbreviate(name, include_wae):
    for a, b in [("Islands", "Is."), ("Island", "Is."), ("North ", "N. "), ("Northern ", "N. "), ("South ", "S. "), ("East ", "E. "),
                 ("Eastern ", "E. "), ("West ", "W. "), ("Western ", "W. "), ("Central ", "C. "), (" and ", " & "), ("Republic", "Rep."),
                 ("United States of America", "U.S.A."), ("United States", "U.S.A."), ("Fed. Rep. of ", ""), ("French ", "Fr."),
                 ("Asiatic", "AS"), ("European", "EU"), ("African", "AF")]:
        name = name.replace(a, b)
    if not include_wae:
        for a, b in [("Bear Is.", "Svalbard"), ("Shetland Is.", "Scotland"), ("AF Italy", "Italy"), ("Sicily", "Italy"),
                     ("Vienna Intl Ctr", "Austria"), ("AF Turkey", "Turkey"), ("EU Turkey", "Turkey")]:
            name = name.replace(a, b)
    return name


ZONE_TEXT = re.compile(r"^(CQ Zone \d+|ITU Zone \d+|AF|AN|AS|EU|NA|OC|SA)$")


def is73(d):
    return any(w in ("73", "RR73") for w in d.words)


LOG_HAS_KG4 = [False]
VARIANCES = [
    ("V1 My Call / Tx colours beat every other rule", "rule",
     lambda d: d.detail.get("oracle rule") in ("myCall", "tx"),
     "WSJT-X sets the My Call / Transmitted-message colours AFTER the worked-before and CQ colours, whatever the rule order "
     "(widgets/displaytext.cpp:620-648 after :496-562). Ours judges them like every other rule, by list order (Paul 2026-12-09: "
     "models/Ft8Highlighter.cpp matchedKeys, 'My call' block; pick() at :17)."),
    ("V2 foreground and background of two rules composed", "composed", lambda d: True,
     "WSJT-X draws the background of the highest rule that has one and the foreground of the highest that has one "
     "(widgets/displaytext.cpp:118-145 set_colours, rules with only a foreground such as LoTW in scheme 1). Ours has one colour per "
     "rule and the first match decides alone (models/Ft8Highlighter.h: 'no composition')."),
    ("V3 a portable / area suffix makes a different call in WSJT-X", "rule",
     lambda d: d.detail.get("oracle rule") in ("call", "callBand") and "/" in d.sender(),
     "WSJT-X's worked-before compares the whole call (logbook/WorkedBefore.cpp call_worked: call.toUpper() as keyed), so W1AW/P and "
     "W1AW/0 are new calls when only W1AW is in the log. Ours looks up the base call (core/DxccWorkedStatus.cpp:98 "
     "Ft8Message::baseCall)."),
    ("V4 KG4xxx calls with a three-letter suffix are United States in WSJT-X", ("rule", "appended"),
     lambda d: re.fullmatch(r"KG4[A-Z]{3}", d.sender()) is not None
     or (LOG_HAS_KG4[0] and "CQ Zone 8" in d.o["appended"]),     # zone 8 (Guantanamo) is 'worked' in ours through a KG4xxx call in the log
     "WSJT-X special-cases KG4 calls that are not 3 or 5 characters as mainland US (logbook/AD1CCty.cpp:188-193); core/CtyDatParser.cpp "
     "has no such rule and gives Guantanamo Bay (so a different zone and entity), for the sender and for the same calls in the log."),
    ("V5 per-call zone overrides in cty.dat", "rule",
     lambda d: d.sender() in d.cty_overrides,
     "cty.dat gives some calls their own CQ / ITU zone, '=N5NPD(3)[6]'. WSJT-X applies them (logbook/AD1CCty.cpp:199-216 fixup); "
     "core/CtyDatParser.cpp:14-20 strips them, so ours uses the entity's zone."),
    ("V6 the appended text of a continent / zone rule is the continent / zone", "appended",
     lambda d: ZONE_TEXT.match(d.detail["oracle"]) is not None,
     "When the top rule is a continent or zone rule WSJT-X appends 'OC', 'CQ Zone 3', 'ITU Zone 6' instead of the country "
     "(widgets/displaytext.cpp:392-405). Ours always shows the country (gui/Ft8PocDialog.cpp decodeCells)."),
    ("V7 country names are not abbreviated", "appended",
     lambda d: d.detail["ours"] and wsjtx_abbreviate(d.detail["ours"], d.sw.get("includeWae", False)) == d.detail["oracle"],
     "WSJT-X shortens names (Islands -> Is., United States -> U.S.A., Fed. Rep. of Germany -> Germany ...) "
     "(widgets/displaytext.cpp:370-398, 441-466). Ours shows the cty.dat name (models/Ft8Highlighter.cpp countryName: only the WAE rule)."),
    ("V8 73 / RR73 messages get no country in ours", "appended",
     lambda d: not d.detail["ours"].strip() and is73(d) and d.detail["oracle"],
     "WSJT-X treats a 73 / RR73 message like a CQ when 'Highlight also messages with 73 or RR73' is on and appends the country of "
     "its sender (widgets/displaytext.cpp:505-511 CQcall, :559 appendWorkedB4). Ours fills the Country cell only for a CQ or with "
     "'Show DXCC for all messages' (gui/Ft8PocDialog.cpp decodeCells: msg.cq || dxccAllMessages)."),
    ("V9 principal prefix shown as cty.dat writes it", "appended",
     lambda d: d.sw.get("ppfx") and d.detail["ours"].lstrip("*").upper() == d.detail["oracle"].upper(),
     "WSJT-X shows looked_up.primary_prefix with cty.dat's '*' (WAE-only entity) removed and its case kept: 'GM/s' "
     "(logbook/AD1CCty.cpp, widgets/displaytext.cpp:392-405 default branch). Ours keeps the '*' and upper-cases "
     "(core/CtyDatParser.cpp primaryPrefix, '*IT9', '*GM/S')."),
    ("V10 a cty.dat entity named by its primary prefix only is not found", "appended",
     lambda d: "4U1VIC" in d.words,
     "cty.dat's 'Vienna Intl Ctr' has only its primary prefix '*4U1V' as a way in; WSJT-X's AD1CCty registers it, "
     "core/CtyDatParser.cpp registers the starred text and never matches 4U1VIC, which falls to Austria."),
]


WITHOUT = []


def classify(diff):
    for vid, kinds, pred, text in VARIANCES:
        if vid.split()[0] in WITHOUT:
            continue
        if diff.kind in ((kinds,) if isinstance(kinds, str) else kinds) and pred(diff):
            return vid
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--oracle", default=ORACLE)
    ap.add_argument("--driver", default=DRIVER)
    ap.add_argument("--out", default=os.path.expanduser("~/ft8-jt9-probe/e2e-results/highlight"))
    ap.add_argument("--real", default=REAL)
    ap.add_argument("--cty", default=CTY)
    ap.add_argument("--no-sandbox", action="store_true")
    ap.add_argument("--tamper", action="store_true", help="falsification: change one of our reported rules")
    ap.add_argument("--without", action="append", default=[], help="falsification: do not accept this variance (e.g. V7)")
    ap.add_argument("--show", type=int, default=3, help="examples per group")
    args = ap.parse_args()
    WITHOUT.extend(args.without)
    for exe in (args.oracle, args.driver, args.real, args.cty):
        if not os.path.exists(exe):
            print("missing:", exe)
            return 1
    paths = inputs.build(os.path.join(args.out, "inputs"), args.real, args.cty)
    overrides = cty_zone_overrides(args.cty)
    LOG_HAS_KG4[0] = re.search(r"<call:\d+>KG4[A-Z]{3}\b", open(os.path.join(args.out, "inputs", "wsjtx_log.adi")).read()) is not None
    problems, groups, counts = [], collections.OrderedDict(), {}
    for setname, path in paths.items():
        doc = json.load(open(path))
        ro = run([args.oracle, "highlight", path])
        rd = run([args.driver, path], sandbox=not args.no_sandbox)
        for who, r in (("oracle", ro), ("driver", rd)):
            with open(os.path.join(args.out, "%s-%s.jsonl" % (who, setname)), "w") as f:
                f.writelines(json.dumps(x) + "\n" for x in r[1])
            if r[0] != 0:
                problems.append("%s %s exited %d: %s" % (setname, who, r[0], r[2].strip()[-300:]))
        if ro[0] or rd[0]:
            continue
        ver = next((r["ctyVersion"] for r in ro[1] if "ctyVersion" in r), "?")
        if args.tamper:
            for r in rd[1]:
                if r.get("case") == "base" and r.get("i") == 0:
                    r["key"] = "dxcc" if r["key"] != "dxcc" else "cq"
                    print("TAMPER: %s base #0: our rule changed to %s" % (setname, r["key"]))
        n, diffs = analyse(setname, doc["rules"], ro[1], rd[1], doc["cases"], overrides)
        counts[setname] = (n, ver)
        for d in diffs:
            groups.setdefault((classify(d), d.kind), []).append(d)
    for s, (n, ver) in counts.items():
        print("%-13s %d decodes compared (cty.dat %s)" % (s, n, ver))
    unexplained = 0
    for (vid, kind), items in sorted(groups.items(), key=lambda g: (g[0][0] is None, str(g[0][0]))):
        if vid is None:
            unexplained += len(items)
            print("\n[UNEXPLAINED] %s: %d" % (kind, len(items)))
        else:
            print("\n[candidate variance] %s: %d decodes" % (vid, len(items)))
        for d in items[:args.show]:
            print("   %s/%s #%d %s" % (d.set, d.case, d.i, json.dumps(d.detail, ensure_ascii=False)))
    print("\nCandidate variances (the lead decides):")
    for vid, kind, pred, text in VARIANCES:
        n = len(groups.get((vid, kind), []))
        print(" - %s [%d]: %s" % (vid, n, text))
    for p in problems:
        print("PROBLEM:", p)
    if problems or unexplained:
        print("\nFAIL: %d unexplained difference(s), %d problem(s)" % (unexplained, len(problems)))
        return 1
    print("\nOK: no unexplained difference (%d decodes in the candidate variances above)" % sum(len(v) for v in groups.values()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
