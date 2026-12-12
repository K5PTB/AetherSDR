#include "core/AdifParser.h"
#include "core/CtyDatParser.h"
#include "core/DxccWorkedStatus.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>

// DxccWorkedStatus: the existing query() behaviour, and the worked-before
// indexes the FT8 highlighting reads (calls, grids and fields, continents and
// zones, each overall and per band, with and without the mode group, and the
// last QSO date per call).

using namespace AetherSDR;

namespace {

int failures = 0;

void check(bool ok, const char* name)
{
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) ++failures;
}

QsoRecord qso(const char* call, const char* band, const char* mode, const char* grid, QDate date)
{
    QsoRecord r;
    r.callsign = QString::fromLatin1(call);
    r.band = QString::fromLatin1(band);
    r.modeGroup = QString::fromLatin1(mode);
    r.gridsquare = QString::fromLatin1(grid);
    r.qsoDate = date;
    return r;
}

} // namespace

// cty.dat looked up as WSJT-X's AD1CCty (E2E T1 highlight comparison, 2026-12-11): the first entity listing an
// entry keeps it, only listed entries match, per-entry overrides apply, KG4 non-2x2 calls are the USA, and the
// principal prefix is shown as cty.dat writes it without the WAE '*'.
void ctyAsWsjtx(const QString& dirPath)
{
    QFile f(dirPath + "/cty2.dat");
    f.open(QIODevice::WriteOnly);
    f.write("Vienna Intl Ctr:          15:  28:  EU:   48.20:   -16.30:    -1.0:  *4U1V:\n    =4U1VIC,=C7A;\n"
            "Shetland Islands:         14:  27:  EU:   60.50:     1.50:     0.0:  *GM/s:\n    =GM0AVR;\n"
            "Scarborough Reef:         27:  50:  AS:   15.08:  -117.72:    -8.0:  BS7:\n    =BS7H;\n"
            "Guantanamo Bay:           08:  11:  NA:   20.00:    75.00:     5.0:  KG4:\n    KG4;\n"
            "China:                    24:  44:  AS:   36.00:  -102.00:    -8.0:  BY:\n    BS,BY;\n"
            "Austria:                  15:  28:  EU:   47.33:   -13.33:    -1.0:  OE:\n    OE,=4U1VIC,=C7A;\n"
            "Bonaire:                  09:  11:  SA:   12.15:    68.27:     4.0:  PJ4:\n    PJ4;\n"
            "European Russia:          16:  29:  EU:   53.65:   -41.37:    -4.0:  UA:\n    R,UA;\n"
            "United States:            05:  08:  NA:   37.53:    91.67:     5.0:  K:\n"
            "    K,W,AA,=N5NPD(3)[6],=K1XYZ{EU}<50.0/-10.0>,AA7(3)[6];\n");
    f.close();
    CtyDatParser cty;
    check(cty.loadFromFile(dirPath + "/cty2.dat"), "cty2: loads");
    const DxccEntity* vic = cty.entityForCallsign("4U1VIC");
    check(vic && vic->name == "Vienna Intl Ctr" && vic->waeOnly && vic->displayPrefix == "4U1V",
          "a call listed by two entities is the first one's (4U1VIC: Vienna Intl Ctr, not Austria)");
    const DxccEntity* oe = cty.entityForCallsign("OE1ABC");
    check(oe && oe->name == "Austria" && !oe->waeOnly && oe->displayPrefix == "OE", "...the other entity keeps the rest");
    const DxccEntity* shet = cty.entityForCallsign("GM0AVR");
    check(shet && shet->displayPrefix == "GM/s" && shet->primaryPrefix == "*GM/S",
          "displayPrefix keeps cty.dat's case without the '*'; the key is unchanged");
    const DxccEntity* bs = cty.entityForCallsign("BS7XYZ");
    check(bs && bs->name == "China" && cty.entityForCallsign("BS7H")->name == "Scarborough Reef",
          "a primary prefix is not a prefix: BS7XYZ is China, only the listed BS7H is Scarborough Reef");
    check(!cty.entityForCallsign("4U1VXX") || cty.entityForCallsign("4U1VXX")->name != "Vienna Intl Ctr",
          "...and 4U1V alone matches nothing of Vienna's");
    const DxccEntity* z = cty.entityForCallsign("N5NPD");
    const DxccEntity* k = cty.entityForCallsign("K5ABC");
    check(z && z->name == "United States" && z->cqZone == 3 && z->ituZone == 6 && k && k->cqZone == 5 && k->ituZone == 8,
          "an exact call's (CQ)[ITU] overrides apply to that call only");
    const DxccEntity* p = cty.entityForCallsign("AA7XY");
    check(p && p->cqZone == 3 && p->ituZone == 6 && cty.entityForCallsign("AA6XY")->cqZone == 5,
          "a prefix's overrides apply to the calls it matches");
    const DxccEntity* c = cty.entityForCallsign("K1XYZ");
    check(c && c->continent == "EU" && qAbs(c->latitude - 50.0) < 1e-9 && qAbs(c->longitude - 10.0) < 1e-9,
          "{continent} and <lat/lon> overrides (longitude west-positive in the file)");
    check(cty.entityByPrefix("K")->cqZone == 5, "the entity itself is untouched");
    check(cty.entityForCallsign("KG4AB")->name == "Guantanamo Bay" && cty.resolvePrimaryPrefix("KG4AB") == "KG4",
          "KG4 2x2: Guantanamo Bay");
    check(cty.entityForCallsign("KG4ABC")->name == "United States" && cty.resolvePrimaryPrefix("KG4ABC") == "K"
              && cty.entityForCallsign("KG4A")->name == "United States",
          "KG4 2x3 and 2x1: the USA (AD1CCty.cpp:188-193)");

    // Compound calls by Radio.cpp effective_prefix: the shorter side, not a portable suffix; /MM and /AM: none.
    const auto name = [&](const char* call) {
        const DxccEntity* e = cty.entityForCallsign(call);
        return e ? e->name : QStringLiteral("(none)");
    };
    check(name("PJ4/W1XX") == "Bonaire" && name("W1XX/PJ4") == "Bonaire", "a prefix before or after the call");
    check(name("W1XX/R") == "United States" && name("W1XX/P") == "United States" && name("W1XX/4") == "United States"
              && name("W1XX/QRP") == "United States" && name("W1XX/LH") == "United States",
          "a portable suffix is not a prefix (W1XX/R is not Russia)");
    check(name("K1ABC/MM") == "(none)" && name("K1ABC/AM") == "(none)" && cty.resolvePrimaryPrefix("K1ABC/MM").isEmpty(),
          "maritime and aeronautical mobiles are in no entity");
    check(name("R1ABC") == "European Russia", "...while R alone is Russia");

    // Highlight by Mode as WSJT-X: the exact mode, MODE or SUBMODE when MODE is MFSK (WorkedBefore.cpp:340-343).
    {
        QFile adif(dirPath + "/modes.adi");
        adif.open(QIODevice::WriteOnly);
        adif.write("<eoh>\n<call:5>K5ABC <band:3>20m <mode:4>MFSK <submode:3>FT4 <qso_date:8>20261201 <eor>\n"
                   "<call:5>K6ABC <band:3>20m <mode:3>FT8 <qso_date:8>20261201 <eor>\n");
        adif.close();
        const QVector<QsoRecord> recs = AdifParser::parseFile(dirPath + "/modes.adi");
        check(recs.size() == 2 && recs[0].mode == "FT4" && recs[1].mode == "FT8" && recs[0].modeGroup == "DATA",
              "ADIF: MODE MFSK + SUBMODE FT4 is FT4, MODE FT8 is FT8; both in the DATA group");
        DxccWorkedStatus m;
        m.load(recs, &cty);
        check(m.callWorked("K5ABC", "20m", "FT4") && !m.callWorked("K5ABC", "20m", "FT8")
                  && m.callWorked("K6ABC", "20m", "FT8") && !m.callWorked("K6ABC", "20m", "FT4"),
              "worked-before by exact mode: FT4 is not FT8");
        check(m.callWorked("K5ABC", "20m", "DATA") && m.callWorked("K5ABC", "20m", ""), "...the group and any mode still match");
    }

    // Worked-before learns a logged call's own zones.
    QsoRecord r = qso("N5NPD", "20m", "DATA", "", QDate(2026, 12, 1));
    r.dxccPrefix = cty.resolvePrimaryPrefix(r.callsign);
    DxccWorkedStatus w;
    w.load({r}, &cty);
    check(w.cqZoneWorked(3, "", "") && w.ituZoneWorked(6, "", "") && !w.cqZoneWorked(5, "", ""),
          "worked-before: a logged call's overridden zones");
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    QFile f(dir.filePath("cty.dat"));
    f.open(QIODevice::WriteOnly);
    f.write("United States:           05:  08:  NA:   37.53:    91.67:     5.0:  K:\n    K,W,N;\n"
            "England:                 14:  27:  EU:   52.77:    -1.47:     0.0:  G:\n    G,M;\n");
    f.close();
    CtyDatParser cty;
    cty.loadFromFile(dir.filePath("cty.dat"));
    ctyAsWsjtx(dir.path());

    QVector<QsoRecord> log = {
        qso("K1ABC", "20m", "DATA", "FN42", QDate(2026, 12, 1)),
        qso("K1ABC", "40m", "PHONE", "FN43", QDate(2026, 12, 8)),
        qso("G3ABC/P", "40m", "CW", "", QDate(2026, 11, 1)),
    };
    for (QsoRecord& r : log) r.dxccPrefix = cty.resolvePrimaryPrefix(r.callsign);
    DxccWorkedStatus w;
    w.load(log, &cty);

    // The original table is unchanged.
    check(w.query("K", "20m", "DATA") == DxccStatus::Worked, "query: worked");
    check(w.query("K", "20m", "CW") == DxccStatus::NewMode, "query: new mode");
    check(w.query("K", "15m", "DATA") == DxccStatus::NewBand, "query: new band");
    check(w.query("DL", "20m", "DATA") == DxccStatus::NewDxcc, "query: new entity");
    check(w.query("", "20m", "DATA") == DxccStatus::Unknown, "query: unknown");
    check(w.totalQsos() == 2 || w.totalQsos() == 3, "totalQsos counts the records with a prefix and band");

    check(w.callWorked("K1ABC", "", "") && w.callWorked("K1ABC", "20m", "") && w.callWorked("K1ABC", "40m", "PHONE"),
          "call: overall, per band, per band and mode");
    check(!w.callWorked("K1ABC", "20m", "PHONE") && !w.callWorked("K1ABC", "15m", "") && !w.callWorked("N0CALL", "", ""),
          "call: not worked on another mode or band, or at all");
    // The call as logged, as WSJT-X's WorkedBefore::call_worked (Paul, 2026-12-11): G3ABC/P is not G3ABC.
    check(w.callWorked("G3ABC/P", "40m", "CW") && !w.callWorked("G3ABC", "", "") && !w.callWorked("K1ABC/P", "", ""),
          "call: the call as logged, a portable call is another call");
    check(w.gridWorked("FN42", "", "") && w.gridWorked("fn42ab", "20m", "DATA") && !w.gridWorked("FN42", "40m", ""),
          "grid: four characters, per band");
    check(!w.gridWorked("FN44", "", "") && w.gridWorked("FN44", "", "", true) && !w.gridWorked("JO62", "", "", true),
          "grid field: a worked field counts only with fieldOnly");
    check(w.continentWorked("NA", "20m", "DATA") && w.continentWorked("EU", "40m", "CW") && !w.continentWorked("EU", "20m", ""),
          "continent: from cty.dat");
    check(w.cqZoneWorked(5, "", "") && w.cqZoneWorked(14, "40m", "") && !w.cqZoneWorked(14, "20m", ""),
          "CQ zone: from cty.dat");
    check(w.ituZoneWorked(8, "", "") && w.ituZoneWorked(27, "40m", "") && !w.ituZoneWorked(28, "", ""),
          "ITU zone: from cty.dat");
    check(w.entityWorked("K", "20m", "") && !w.entityWorked("G", "20m", ""), "entity");
    check(w.lastQsoDate("K1ABC") == QDate(2026, 12, 8) && w.lastQsoDate("G3ABC") == QDate(2026, 11, 1)
              && !w.lastQsoDate("N0CALL").isValid(),
          "last QSO date: the latest per base call");

    // Without cty.dat the continent and zone indexes stay empty; the rest works.
    DxccWorkedStatus bare;
    bare.load(log);
    check(!bare.continentWorked("NA", "", "") && !bare.cqZoneWorked(5, "", "") && bare.callWorked("K1ABC", "", ""),
          "no cty.dat: no continents or zones");

    // add(): one QSO learned without a re-read (the FT8 tool's Log QSO), the same as load() would have.
    QsoRecord fresh = qso("W2XYZ", "20m", "DATA", "FN30", QDate(2026, 12, 10));
    fresh.dxccPrefix = cty.resolvePrimaryPrefix(fresh.callsign);
    const int before = w.totalQsos();
    check(!w.callWorked("W2XYZ", "20m", "DATA") && !w.gridWorked("FN30", "", ""), "add: not worked before");
    w.add(fresh, &cty);
    check(w.callWorked("W2XYZ", "20m", "DATA") && w.callWorked("W2XYZ", "", "") && !w.callWorked("W2XYZ", "40m", "")
              && w.gridWorked("FN30", "20m", "DATA") && w.lastQsoDate("W2XYZ") == QDate(2026, 12, 10)
              && w.totalQsos() == before + 1,
          "add: the call, grid, band, mode group, date and the total follow at once");
    DxccWorkedStatus reloaded;
    QVector<QsoRecord> all = log;
    all.append(fresh);
    reloaded.load(all, &cty);
    check(reloaded.totalQsos() == w.totalQsos() && reloaded.callWorked("W2XYZ", "20m", "DATA")
              && reloaded.query("K", "20m", "DATA") == w.query("K", "20m", "DATA"),
          "add: the same as loading the log with the QSO in it");

    w.clear();
    check(!w.callWorked("K1ABC", "", "") && !w.lastQsoDate("K1ABC").isValid() && w.totalQsos() == 0, "clear");
    return failures == 0 ? 0 : 1;
}
