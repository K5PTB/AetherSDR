#!/usr/bin/env python3
"""Writes qsos.json, the input matrix both ft8_logbook_driver and wsjtx_logbook_oracle read. Run it to regenerate."""
import json, os

base = dict(call="W1ABC", grid="FN42", mode="FT8", rptSent="-10", rptRcvd="-12", band="20m", dialHz=14076500,
            on="2026-12-10T18:00:15Z", off="2026-12-10T18:01:00Z", myCall="K5PTB", myGrid="EM10",
            specOp="NONE", comments="", name="", txPower="", operatorCall="", propMode="", satellite="",
            satMode="", freqRx="", xSent="", xRcvd="", cabrillo=False)
qsos = []
t = [0]

def add(**kw):
    q = dict(base)
    q.update(kw)
    t[0] += 1
    if "on" not in kw:  # distinct times, out of order on purpose (every 3rd goes back an hour)
        m = t[0]
        h = 18 - (1 if m % 3 == 0 else 0)
        q["on"] = "2026-12-10T%02d:%02d:15Z" % (h, m % 60)
        q["off"] = "2026-12-10T%02d:%02d:55Z" % (h, m % 60)
    qsos.append(q)

# modes, grids
add()
add(grid="FN42ab")
add(grid="")
add(mode="FT4", dialHz=14080500)
add(mode="FT4", grid="FN42ab", dialHz=14080500)
add(mode="FT4", grid="")
# optional fields, each on (others off)
add(txPower="5")
add(comments="TNX QSO 73")
add(name="Bob")
add(operatorCall="W1OPR")
add(propMode="TR")
add(propMode="SAT", satellite="AO-91", satMode="U/V")
add(satellite="AO-91", satMode="U/V")          # set without propMode SAT: WSJT-X's dialog clears them, the record writer does not
add(freqRx="14.076800")
add(myGrid="")
add(txPower="5", comments="TNX QSO 73", name="Bob", operatorCall="W1OPR", propMode="SAT", satellite="AO-7",
    satMode="V/U", freqRx="14.076800")
add(mode="FT4", txPower="100", comments="FT4 all", name="Ann", operatorCall="K5OPR", propMode="TR", freqRx="14.080800")
# text oddities
add(name="Jos\u00e9", comments="caf\u00e9 \u00f1")
add(comments="euro \u20ac end")
add(comments='He said "73" & <bye> \\ + % # = ?')
add(comments="spaces  inside  ")
# compound and nonstandard calls
add(call="VK9/W1ABC", grid="")
add(call="W1ABC/P")
add(call="PJ4/K1ABC", grid="FK52")
add(call="K1ABC/MM", grid="")
# midnight boundary
add(on="2026-12-10T23:59:45Z", off="2026-12-11T00:00:30Z")
add(mode="FT4", on="2026-12-31T23:59:50Z", off="2027-01-01T00:00:20Z", dialHz=14080500)

# contest activities: (specOp, [(xSent, xRcvd, extras)])
def contest(op, items, **common):
    for xs, xr, *ex in items:
        kw = dict(common)
        kw.update(ex[0] if ex else {})
        add(specOp=op, xSent=xs, xRcvd=xr, cabrillo=True, **kw)

contest("NA_VHF", [("EM10", "FN42"), ("EM10", "FN42", dict(grid="FN42", dialHz=50313500, band="6m"))], rptSent="", rptRcvd="")
contest("WW_DIGI", [("EM10", "JN48")], rptSent="", rptRcvd="")
contest("ARRL_DIGI", [("EM10", "DM79")], rptSent="", rptRcvd="")
contest("EU_VHF", [("590001 EM10AB", "570012 JN48UP", dict(dialHz=144174500, band="2m")),
                   ("590000 EM10AB", "570000 JN48UP", dict(dialHz=144174500, band="2m", call="DL1XYZ")),   # zero serial
                   ("59 EM10AB", "57 JN48UP", dict(call="OE1ABC")),                                       # no serial, short words
                   ("590001", "570012", dict(call="G4ABC")),                                              # one word
                   ("EM10AB 590001", "JN48UP 570012", dict(call="F4ABC")),                                # serial last
                   ("590002 EM10AB", "5700A2 JN48UP", dict(call="HB9ABC"))],                             # a non-numeric first word
        mode="FT8")
contest("FIELD_DAY", [("6A SNJ", "3A WPA"), ("6A SNJ", "1D DX", dict(call="DL1XYZ")), ("6A SNJ", "2B STX", dict(call="W5ABC")),
                      ("6A SNJ", "3A", dict(call="W6ABC")),                                    # one word
                      ("6A SNJ", "3A WPA X", dict(call="W7ABC")),                              # three words
                      ("6A SNJ", "3 WPA", dict(call="W8ABC")),                                 # numeric first word, 1 char
                      ("6A SNJ", "1234 AB", dict(call="W9ABC")),                               # numeric first word, > 3 chars
                      ("6A SNJ", "3A 12", dict(call="W0ABC")),                                 # numeric second word
                      ("6A SNJ", "3A 0", dict(call="K0ABC")),                                  # "0" is not a serial
                      ("6A 0007", "3A WPA", dict(call="K1ABC")),                               # serial-looking last word of xSent
                      ("6A 0", "3A WPA", dict(call="K2ABC"))])                                 # "0" last word of xSent
contest("RTTY", [("589 0001", "579 NJ"), ("589 0001", "579 0023", dict(call="JA1ABC")),
                 ("599 0", "599 0", dict(call="K3ABC")),                                       # "0" serials both ways
                 ("599 TX", "599 CA", dict(call="K4ABC")),                                     # sent state, not a serial
                 ("599 0002", "599 DX", dict(call="K5ABC")),
                 ("589 0001", "579", dict(call="K6ABC")),                                      # one word
                 ("589 0001", "5790 NJ", dict(call="K7ABC")),                                  # numeric first word of 4: EU rule
                 ("5890001 TX", "579 NJ", dict(call="K8ABC"))])                                # EU first-word rule on xSent
contest("NONE", [("6A SNJ", "3A WPA", dict(call="N1ABC")), ("579 0023", "579 NJ", dict(call="N2ABC"))])   # exchange without an activity
for q in qsos[-2:]:
    q["cabrillo"] = False
contest("FOX", [("", "")], rptSent="-10")
qsos[-1]["cabrillo"] = False
contest("HOUND", [("", "")], rptSent="-10")
qsos[-1]["cabrillo"] = False

# Cabrillo frequencies across the bands (contest NA VHF exchange), one QSO each; then a dupe pair
freqs = [("160m", 1840500), ("80m", 3573500), ("60m", 5357500), ("40m", 7074500), ("30m", 10136500), ("20m", 14074500),
         ("17m", 18100500), ("15m", 21074500), ("12m", 24915500), ("10m", 28074500), ("8m", 40680000),
         ("6m", 50313500), ("6m", 50400000), ("5m", 56000000), ("4m", 70154000), ("2m", 144174500), ("2m", 145000000),
         ("1.25m", 222100000), ("70cm", 432065000), ("33cm", 903000000), ("23cm", 1296100000),
         ("13cm", 2304100000), ("9cm", 3400000000), ("6cm", 5760100000), ("3cm", 10368100000), ("", 29900000),
         ("", 14400000), ("", 100000000)]
for i, (b, f) in enumerate(freqs):
    add(specOp="NA_VHF", call="W%dX%s" % (i % 10, chr(65 + i % 26)), band=b, dialHz=f, xSent="EM10", xRcvd="FN42",
        rptSent="", rptRcvd="", cabrillo=True)
add(specOp="NA_VHF", call="DUPE1A", band="20m", dialHz=14074500, xSent="EM10", xRcvd="FN31", rptSent="", rptRcvd="", cabrillo=True)
add(specOp="NA_VHF", call="DUPE1A", band="20m", dialHz=14075900, xSent="EM10", xRcvd="FN31", rptSent="", rptRcvd="", cabrillo=True)  # dupe (same band)
add(specOp="NA_VHF", call="DUPE1A", band="40m", dialHz=7074500, xSent="EM10", xRcvd="FN31", rptSent="", rptRcvd="", cabrillo=True)    # not a dupe
add(specOp="NA_VHF", call="DUPE1A", band="2m", dialHz=144174500, xSent="EM10", xRcvd="FN31", rptSent="", rptRcvd="", cabrillo=True)
add(specOp="NA_VHF", call="DUPE1A", band="2m", dialHz=144200000, xSent="EM10", xRcvd="FN31", rptSent="", rptRcvd="", cabrillo=True)  # dupe

doc = dict(myCall="K5PTB", eqslNick="E2E Test QTH", cloudlog=dict(key="cl-key-123", stationId=7), qsos=qsos)
here = os.path.dirname(os.path.abspath(__file__))
with open(os.path.join(here, "qsos.json"), "w") as f:
    json.dump(doc, f, indent=1, ensure_ascii=False)
    f.write("\n")
print(len(qsos), "QSOs")
