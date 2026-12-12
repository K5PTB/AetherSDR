"""Builds the input files both programs read for the highlight comparison (see compare.py): the ADIF log, the LoTW
users CSV, and one JSON per rule set (scheme 1, and a reordered set with several rules disabled)."""
import datetime, json, os, re

MY_CALL, MY_GRID = "K5PTB", "EM10"
TYPES = ["CQ", "MyCall", "Tx", "DXCC", "DXCCBand", "Grid", "GridBand", "Call", "CallBand", "Continent", "ContinentBand",
         "CQZone", "CQZoneBand", "ITUZone", "ITUZoneBand", "LotW"]

# Reordered rules (highest priority first), each with its own background AND foreground, so the colours say which rule
# decided; several disabled.
REORDERED = [("Tx", True), ("CallBand", True), ("LotW", True), ("MyCall", True), ("CQZoneBand", True), ("DXCC", True),
             ("ContinentBand", True), ("Grid", True), ("ITUZone", False), ("Continent", False), ("CQZone", True),
             ("DXCCBand", False), ("GridBand", True), ("Call", False), ("ITUZoneBand", True), ("CQ", True)]


def reordered_rules():
    rules = []
    for n, (t, en) in enumerate(REORDERED):
        rules.append({"type": t, "enabled": en, "bg": "#%02x%02x%02x" % (0x10 + n * 13, 0xf0 - n * 11, 0x30 + (n * 37) % 160),
                      "fg": "#%02x%02x%02x" % (0x80 + n * 7, (n * 53) % 200, 0xe0 - n * 9)})
    return rules


def scheme1_lotw_on():
    """WSJT-X's default rules (DecodeHighlightingModel.cpp:26-43) with LoTW enabled: its foreground-only colour is drawn over
    whichever background rule applies, which a one-colour rule cannot do."""
    d = [("MyCall", True, None, "#ff6666"), ("Continent", True, None, "#ff0063"), ("ContinentBand", True, None, "#ff99c2"),
         ("CQZone", True, None, "#ffbf00"), ("CQZoneBand", True, None, "#ffe499"), ("ITUZone", False, None, "#a6ff00"),
         ("ITUZoneBand", False, None, "#ddff99"), ("DXCC", True, None, "#ff00ff"), ("DXCCBand", True, None, "#ffaaff"),
         ("Grid", False, None, "#ff8000"), ("GridBand", False, None, "#ffcc99"), ("Call", False, None, "#00ffff"),
         ("CallBand", False, None, "#99ffff"), ("LotW", True, "#990000", None), ("CQ", True, None, "#66ff66"),
         ("Tx", True, None, "#ffff00")]
    return [{"type": t, "enabled": e, "fg": f, "bg": b} for t, e, f, b in d]


def fmt(utc, snr, dt, hz, msg):
    """jt9's line: "hhmmss snr dt hz ~  message", message from column 24."""
    return "%6s%4d%5.1f%5d ~  %s" % (utc, snr, dt, hz, msg)


def real_lines(tsv):
    out = []
    for l in open(tsv).read().splitlines()[1:]:
        utc, snr, dt, hz, msg = l.split("\t")
        out.append(fmt(utc, int(snr), float(dt), int(hz), msg))
    return out


SYNTH = [
    # CQ, worked-before flavours (see the log in adif_records)
    "CQ W1AW FN31",            # everything worked on 20 m: only CQ
    "CQ K1ABC FN42",           # call and grid worked on 40 m only; US worked on 20 m
    "CQ N0XYZ EN34",           # new call, new grid, US worked
    "CQ DL2XYZ JO40",          # Germany worked on 20 m, grid JO40 worked on 20 m, new call
    "CQ DL3ABC JO31",          # new call and grid, Germany worked
    "CQ VK2ABC QF56",          # worked on 40 m only: every "on band" rule
    "CQ VK3XYZ QF22",          # Australia worked on 40 m only, new call, new grid
    "CQ ZS6XYZ KG44",          # Africa: worked as CW on 20 m (byMode) and EA8 on 40 m
    "CQ PY2XYZ GG77",          # South America worked on 15 m only
    "CQ ZL1ABC RF73",          # new DXCC, new continent zone: Oceania is worked, NZ zones are not
    "CQ KC4ABC",               # Antarctica: new continent, no grid
    "CQ W6ABC CM87",           # US worked, but a new CQ zone (3) and ITU zone (6)
    "CQ DX K1ABC FN42",        # directional CQ words
    "CQ NA N0XYZ EN34",
    "CQ POTA W6ABC",           # no grid
    "QRZ W1AW",
    "CQ W1AW/P FN31",          # compound calls
    "CQ DL1ABC/P JO40",
    "CQ VK9/W1ABC",
    "CQ PJ4/K1ABC FK52",
    "CQ DL3ABC",               # no grid
    "CQ <DL1ABC>",             # hashed call
    # WAE entities (shown under the DXCC they belong to unless "Include extra WAE entities")
    "CQ IT9ABC JM68", "CQ 2M0ZET IO90", "CQ IG9ABC JM75", "CQ TA1ABC KN41", "CQ 4U1VIC JN88", "CQ I1ABC JN35",
    "CQ GM3XYZ IO85", "CQ JW/LB2PG JQ68",
    # LoTW (list: N0XYZ and DL3LOT active, W1AW stale)
    "CQ DL3LOT JO40", "CQ K9LOT EN50",
    # to my call, mentioning my call, mine
    "K5PTB W1AW FN31", "K5PTB DL1ABC R-05", "K5PTB DL1ABC RR73", "K5PTB N0XYZ 73", "W1AW K5PTB 73", "W1AW K5PTB -12",
    "CQ K5PTB EM10", "<K5PTB> DL1ABC +03", "DL1ABC <K5PTB> R+01",
    # 73 / RR73 between others
    "W1AW DL3ABC RR73", "N0XYZ DL3ABC 73", "DL3LOT VK3XYZ RR73", "VK2ABC W6ABC 73",
    # ordinary messages
    "W1AW N0XYZ -10", "DL3ABC W1AW R-12", "VK3XYZ JA1XYZ RRR", "JA1ABC PY2XYZ GG77",
]
SYNTH_LINES = [fmt("153015", -10 + (i % 15), 0.1 * (i % 7) - 0.3, 500 + 40 * i, m) for i, m in enumerate(SYNTH)]

# switches per case (WSJT-X: highlight_by_mode, OnlyFieldsSought, Highlight73, IncludeWAEEntities, AlwaysShowCountryNames, DXCCEntity, PrincipalPrefix)
CASES = [
    ("base", {}), ("highlight73-off", {"highlight73": False}), ("wae-on", {"includeWae": True}), ("by-mode", {"byMode": True}),
    ("only-fields", {"onlyFields": True}), ("dxcc-off", {"dxcc": False}), ("country-names", {"countryNames": True}),
    ("prefixes", {"ppfx": True}),
]


def adif_records(real_msgs):
    recs = [("W1AW", "FN31", "20m", "FT8"), ("K1ABC", "FN42", "40m", "FT8"), ("DL1ABC", "JO40", "20m", "FT8"),
            ("JA1ABC", "PM95", "20m", "FT8"), ("VK2ABC", "QF56", "40m", "FT8"), ("ZS6ABC", "KG33", "20m", "CW"),
            ("EA8ABC", "IL28", "40m", "FT8"), ("PY2ABC", "GG66", "15m", "FT8"), ("F5ABC", "JN18", "20m", "FT4"),
            ("I1ABC", "JN35", "20m", "FT8"), ("GM3ABC", "IO85", "20m", "FT8")]
    # some of the real stations: every 6th worked on 20 m, every 11th on 40 m (grid from their message)
    n = 0
    for call, grid in real_msgs:
        n += 1
        if n % 6 == 0:
            recs.append((call, grid, "20m", "FT8"))
        elif n % 11 == 0:
            recs.append((call, grid, "40m", "FT8"))
    return recs


def write_adif(path, recs):
    with open(path, "w") as f:
        f.write("ADIF Export\n<adif_ver:5>3.1.1\n<programid:6>WSJT-X\n<EOH>\n")
        for call, grid, band, mode in recs:
            mf = "<mode:%d>%s" % (len(mode), mode) if mode != "FT4" else "<mode:4>MFSK <submode:3>FT4"
            f.write("<call:%d>%s <gridsquare:%d>%s %s <band:%d>%s <qso_date:8>20260101 <time_on:6>120000 <eor>\n"
                    % (len(call), call, len(grid), grid, mf, len(band), band))


def write_lotw(path, real_msgs):
    today = datetime.date.today()
    rows = [("N0XYZ", 10), ("DL3LOT", 20), ("K9LOT", 364), ("W1AW", 400), ("DL1ABC", 366)]   # 364 in, 366 and 400 out of 365 days
    calls = [c for c, _ in real_msgs]
    for i, c in enumerate(dict.fromkeys(calls)):
        if i % 4 == 0:
            rows.append((c, 30))
        elif i % 7 == 0:
            rows.append((c, 500))
    with open(path, "w") as f:
        for c, days in rows:
            f.write("%s,%s,12:00:00\n" % (c, (today - datetime.timedelta(days=days)).isoformat()))


def real_stations(lines):
    """(call, grid) of the sender of each real CQ message, for the log and the LoTW list."""
    out = []
    for l in lines:
        w = l[24:].split()
        if len(w) >= 3 and w[0] == "CQ":
            call = w[-2] if re.fullmatch(r"[A-R]{2}\d\d", w[-1]) else w[-1]
            grid = w[-1] if re.fullmatch(r"[A-R]{2}\d\d", w[-1]) else ""
            if grid:
                out.append((call, grid))
    return out


def build(outdir, real_tsv, cty):
    os.makedirs(outdir, exist_ok=True)
    real = real_lines(real_tsv)
    stations = real_stations(real)
    write_adif(os.path.join(outdir, "wsjtx_log.adi"), adif_records(stations))
    write_lotw(os.path.join(outdir, "lotw.csv"), stations)
    cases = [{"name": "real", "band": "20m", "dialMhz": 14.074, "switches": {}, "lines": real}]
    for name, sw in CASES:
        cases.append({"name": name, "band": "20m", "dialMhz": 14.074, "switches": sw, "lines": SYNTH_LINES})
    cases.append({"name": "compound-mycall", "band": "20m", "dialMhz": 14.074, "myCall": "PJ4/K5PTB", "switches": {},
                  "lines": [fmt("153030", -8, 0.2, 1500, m) for m in
                            ["PJ4/K5PTB W1AW FN31", "W1AW PJ4/K5PTB -10", "K5PTB W1AW -12", "W1AW K5PTB 73", "CQ PJ4/K5PTB FK52",
                             "<PJ4/K5PTB> DL1ABC +03", "CQ W1AW FN31"]]})
    paths = {}
    for setname, rules in (("scheme1", "scheme1"), ("scheme1-lotw", scheme1_lotw_on()), ("reordered", reordered_rules())):
        doc = {"myCall": MY_CALL, "myGrid": MY_GRID, "mode": "FT8", "ctyFile": cty, "adif": os.path.join(outdir, "wsjtx_log.adi"),
               "lotw": os.path.join(outdir, "lotw.csv"), "rules": rules, "cases": cases}
        p = os.path.join(outdir, "input-%s.json" % setname)
        json.dump(doc, open(p, "w"), indent=1)
        paths[setname] = p
    return paths
