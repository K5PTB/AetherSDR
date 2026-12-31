#include "core/DxccColorProvider.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>

// DxccColorProvider's worked-before answers are built only once asked for, and follow the newest import.

using namespace AetherSDR;

namespace {

int failures = 0;

void check(bool ok, const char* name)
{
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) { ++failures; }
}

template <typename Done>
bool waitFor(Done done)
{
    QElapsedTimer timer;
    timer.start();
    while (!done() && timer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return done();
}

QByteArray adif(const char* call, const char* grid)
{
    return QByteArray("<CALL:") + QByteArray::number(qstrlen(call)) + '>' + call + "<GRIDSQUARE:4>" + grid
        + "<BAND:3>20m<MODE:3>FT8<QSO_DATE:8>20261201<EOR>\n";
}

bool worked(const DxccColorProvider& p, const char* call)
{
    return p.workedBefore().callWorked(QString::fromLatin1(call), QStringLiteral("20m"), QStringLiteral("FT8"));
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir dir;
    const auto write = [&](const char* name, const QByteArray& body) {
        QFile f(dir.filePath(QString::fromLatin1(name)));
        check(f.open(QIODevice::WriteOnly) && f.write(body) == body.size(), "(a test file is written)");
        return f.fileName();
    };
    const QString cty = write("cty.dat",
        "United States:           05:  08:  NA:   37.53:    91.67:     5.0:  K:\n    K,W,N;\n"
        "England:                 14:  27:  EU:   52.77:    -1.47:     0.0:  G:\n    G,M;\n");
    const QString log = write("log.adi", "<EOH>\n" + adif("K1ABC", "FN42") + adif("G3ABC", "IO91"));
    const QString smaller = write("smaller.adi", "<EOH>\n" + adif("G3ABC", "IO91"));

    const QString other = write("other.adi", "<EOH>\n" + adif("N5OTH", "EM12"));

    DxccColorProvider p;
    p.loadCtyDat(cty);
    int imports = 0;
    QObject::connect(&p, &DxccColorProvider::importFinished, [&](int, int) { ++imports; });

    p.importAdifFile(log);
    check(waitFor([&] { return imports == 1; }) && p.qsoCount() == 2, "the log is imported");
    check(p.workedBefore().isEmpty(), "no worked-before index until the FT8 tool asks");

    p.enableWorkedBefore();
    check(waitFor([&] { return imports == 2; }) && worked(p, "K1ABC") && worked(p, "G3ABC"),
          "asking reads the log again: its calls are worked");
    check(p.workedBefore().cqZoneWorked(14, {}, {}) && p.workedBefore().gridWorked(QStringLiteral("FN42"), {}, {}),
          "zones and grids too");
    p.enableWorkedBefore();
    QCoreApplication::processEvents();
    check(imports == 2 && worked(p, "K1ABC"), "asking twice does nothing");

    // Two imports in a row: the last one wins.
    const int at = imports;
    p.importAdifFile(other);
    p.importAdifFile(smaller);
    check(waitFor([&] { return imports == at + 2; }) && p.qsoCount() == 1 && worked(p, "G3ABC")
              && !worked(p, "N5OTH") && !worked(p, "K1ABC"),
          "two imports in a row end with the last one's QSOs");

    // The window opened before any import.
    DxccColorProvider early;
    early.loadCtyDat(cty);
    int earlyImports = 0;
    QObject::connect(&early, &DxccColorProvider::importFinished, [&](int, int) { ++earlyImports; });
    early.enableWorkedBefore();
    check(early.workedBefore().isEmpty(), "no log: nothing is worked");
    early.importAdifFile(log);
    check(waitFor([&] { return earlyImports == 1; }) && worked(early, "K1ABC"), "the first import is indexed at once");

    // The FT8/FT4 window's own log, beside the import.
    DxccColorProvider both;
    both.loadCtyDat(cty);
    int changes = 0;
    QObject::connect(&both, &DxccColorProvider::importFinished, [&](int, int) { ++changes; });
    both.loadOwnLog(other);
    check(waitFor([&] { return changes == 1; }) && worked(both, "N5OTH") && both.qsoCount() == 1, "the window's own log is read");
    both.importAdifFile(log);
    check(waitFor([&] { return changes == 2; }) && worked(both, "N5OTH") && worked(both, "K1ABC") && both.qsoCount() == 3,
          "an import keeps its QSOs");
    both.loadOwnLog(smaller);
    waitFor([&] { return changes == 3; });
    check(both.qsoCount() == 3, "a QSO in both logs counts once");
    QsoRecord now;
    now.callsign = QStringLiteral("K1ABC");
    now.band = QStringLiteral("20m");
    now.modeGroup = QStringLiteral("DATA");
    now.mode = QStringLiteral("FT4");
    now.qsoDate = QDate(2026, 12, 1);
    check(!both.workedBefore().callWorked(now.callsign, now.band, now.mode), "(K1ABC was not worked in FT4)");
    both.addQso(now);
    check(both.workedBefore().callWorked(now.callsign, now.band, now.mode) && both.qsoCount() == 4,
          "a QSO just logged is known at once, and FT4 is another QSO than FT8 on the same day");
    both.importAdifFile(smaller);
    const int at2 = changes;
    check(waitFor([&] { return changes > at2; }) && both.qsoCount() == 3 && worked(both, "N5OTH")
              && both.workedBefore().callWorked(now.callsign, now.band, now.mode),
          "...and stays known after the next import");

    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
