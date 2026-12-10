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
    check(w.callWorked("G3ABC", "40m", "CW") && w.callWorked("G3ABC/P", "", ""), "call: by base call");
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
