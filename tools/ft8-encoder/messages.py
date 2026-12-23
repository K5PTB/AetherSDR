"""Messages for compare.py: every type the packer makes, the shapes that nearly are one, and random mixtures. Seeded, so
the list is the same each time."""
import random

CALLS = ["K1ABC", "W9XYZ", "G4ABC", "JA1ABC", "W1A", "K1A", "K1AB", "KH6A", "KH6AB", "VK2ABC", "2E0ABC", "3Y0X", "4X6ZZ",
         "9A1AAA", "A61AB", "5B4AHJ", "N0AB", "KA0DEF", "G3AAA", "PA3XYZ", "OH2ABC", "VE3XYZ", "LU1AA", "R1ABC", "RA9XYZ"]
COMPOUND = ["K1ABC/R", "K1ABC/P", "G4ABC/P", "PJ4/K1ABC", "KH1/KH7Z", "K1ABC/QRP", "W9XYZ/7", "VE3/K1ABC", "DL/K1ABC",
            "K1ABC/MM", "PJ4X/K1ABC", "VP2E/K1ABC", "HB9XYZ/P", "W9XYZ/R", "JA1ABC/1", "ZS6/K1ABC", "3DA0XYZ", "3XY1T"]
SPECIAL = ["YW18FIFA", "DA2020", "II0IARU", "9A100AAA", "TM100ABC", "VERYLONGCALLSIGN", "K1ABCDEFGH", "K1ABCD", "1ABCDE",
           "AB", "K1", "5"]
HASHED = ["<K1ABC>", "<PJ4/K1ABC>", "<YW18FIFA>", "<W9XYZ>", "<G4ABC/P>", "<PA3XYZ>", "<KH1/KH7Z>", "<HB9XYZ/P>", "<AB>",
          "<...>", "<K1ABC", "K1ABC>", "<>"]
GRIDS = ["FN42", "EN37", "JO22", "IO91", "AA00", "RR99", "CM87", "QF22", "DM79", "SS00", "IO91NP", "JO22DB", "FN42AB",
         "RR99XX", "FN42YY"]
REPORTS = ["%+03d" % r for r in range(-30, 50)] + ["-50", "+50", "+99", "-99", "+100", "-0", "+5", "-9"]
ENDS = ["RRR", "RR73", "73", "R", "RR", "TNX", ""]
CQS = ["CQ", "CQ DX", "CQ NA", "CQ 000", "CQ 123", "CQ 999", "CQ 1000", "CQ 12", "CQ TEST", "CQ FD", "CQ RU", "CQ WW",
       "CQ POTA", "CQ ABCDE", "CQ A", "QRZ", "DE", "CQ 1A"]
SECTIONS = ["AB", "AK", "AL", "BC", "CO", "CT", "EB", "EMA", "ENY", "EPA", "GA", "KS", "KY", "LAX", "MDC", "NFL", "NLI",
            "NNJ", "ONE", "PAC", "SCV", "STX", "WCF", "WI", "WWA", "WY", "DX", "PE", "NB", "XX"]
TEXT = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ+-./?"


def messages():
    rnd = random.Random(7719)
    out = {}

    def add(*parts):
        m = " ".join(" ".join(parts).upper().split())
        if 0 < len(m) <= 37:
            out[m] = None

    # two calls and a report, a grid or an ending
    for a, b in [("K1ABC", "W9XYZ"), ("G4ABC/R", "K1ABC"), ("K1ABC", "PA3XYZ/R"), ("<PJ4/K1ABC>", "W9XYZ"),
                 ("W9XYZ", "<YW18FIFA>"), ("G4ABC/P", "PA3XYZ")]:
        for tail in REPORTS + ENDS + GRIDS:
            add(a, b, tail)
            add(a, b, "R" + tail if tail in REPORTS else "R " + tail)
    # CQ
    for cq in CQS:
        for call in ["K1ABC", "K1ABC/R", "G4ABC/P", "PJ4/K1ABC", "YW18FIFA", "<K1ABC>", "W1A", "K1ABCDEFGH"]:
            for tail in ["FN42", "", "R FN42", "-11", "73"]:
                add(cq, call, tail)
    # a Fox's double message
    for report in range(-32, 36, 2):
        add("K1ABC RR73; W9XYZ <KH1/KH7Z> %+03d" % report)
    for a, b, c in [("G4ABC", "PA3XYZ", "<PJ4/K1ABC>"), ("PJ4/K1ABC", "W9XYZ", "<KH1/KH7Z>"), ("K1ABC", "W9XYZ", "KH1/KH7Z"),
                    ("JA1ABC", "W1A", "<YW18FIFA>")]:
        add(a, "RR73;", b, c, "-11")
        add(a, "RR73", b, c, "-11")
    # ARRL Field Day
    for section in SECTIONS:
        add("K1ABC W9XYZ 6A", section)
        add("K1ABC W9XYZ R 17B", section)
    for transmitters in range(0, 34):
        add("WA9XYZ KA1ABC %d%s EMA" % (transmitters, rnd.choice("ABCDEFGHI")))
    # RTTY Roundup
    for report in ["529", "549", "569", "579", "589", "599", "5", "519", "609"]:
        for exchange in ["MA", "WI", "NB", "X99", "0013", "7999", "8000", "8172", "1", "AA"]:
            add("K1ABC W9XYZ", report, exchange)
            add("TU; W9XYZ K1ABC R", report, exchange)
    # EU VHF contest
    for exchange in [520001, 529999, 540000, 580071, 590003, 592047, 592048, 594095, 594096, 519999, 595000]:
        for grid in ["IO91NP", "JO22DB", "RR99XX", "JO22", "IO91YY"]:
            add("<PA9XYZ> <G4ABC/P>", str(exchange), grid)
            add("<G4ABC/P> <PA9XYZ> R", str(exchange), grid)
    for call in ["K1EYX", "K1FZA", "G4BBF", "JA1DVB"]:   # calls whose 12-bit hash is 0
        add("<%s> <W9XYZ> 590003 IO91NP" % call)
        add("<%s> PJ4/K1ABC 73" % call)
    # calls that don't fit the standard form
    for call in COMPOUND + SPECIAL:
        for other in ["<W9XYZ>", "<PA3XYZ>", "K1ABC"]:
            for tail in ["", "RRR", "RR73", "73", "FN42", "-11"]:
                add(other, call, tail)
                add(call, other, tail)
    # telemetry and free text
    for n in range(1, 19):
        add("".join(rnd.choice("0123456789ABCDEF") for _ in range(n)))
    for m in ["7FFFFF000000000000", "800000000000000000", "FFFFFFFFFFFFFFFFFF", "TNX BOB 73 GL", "HELLO WORLD", "73 DE K1ABC",
              "CQ CQ CQ", "HI @ THERE", "ABCDEFGHIJKLMN", "K1ABC", "RRR", "PJ4/K1ABC 37", "K1ABC FN42 37", "K1ABC/ABC 37"]:
        add(m)
    for c in TEXT[1:]:
        add(c * 13)
    for _ in range(150):
        add("".join(rnd.choice(TEXT) for _ in range(rnd.randint(1, 14))))
    # mixtures
    def call():
        return rnd.choice(rnd.choice([CALLS, CALLS, CALLS, COMPOUND, SPECIAL, HASHED]))

    def tail():
        return rnd.choice(rnd.choice([GRIDS, REPORTS, ["R" + r for r in REPORTS], ENDS, SECTIONS]))

    for _ in range(2500):
        shape = rnd.random()
        if shape < 0.3:
            add(rnd.choice(CQS), call(), tail())
        elif shape < 0.65:
            add(call(), call(), tail())
        elif shape < 0.8:
            add(call(), call(), "R", tail())
        elif shape < 0.9:
            add(call(), call(), tail(), tail())
        else:
            add(*[call() for _ in range(rnd.randint(1, 4))])
    return list(out)
