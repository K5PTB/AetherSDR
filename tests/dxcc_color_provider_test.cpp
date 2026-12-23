#include "core/AdifParser.h"
#include "core/DxccColorProvider.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>

// DxccColorProvider's side of the FT8 tool: worked-before answers are built only once asked for,
// off the GUI thread, and the tool's own QSOs count once whatever the app's import holds.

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

QsoRecord qso(const char* call, const char* grid)
{
    QsoRecord r;
    r.callsign = QString::fromLatin1(call);
    r.band = QStringLiteral("20m");
    r.modeGroup = QStringLiteral("DATA");
    r.mode = QStringLiteral("FT8");
    r.gridsquare = QString::fromLatin1(grid);
    r.qsoDate = QDate(2026, 12, 1);
    return r;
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

    // The tool logs two QSOs: one new, one the import has.
    p.addQso(qso("W2NEW", "FN30"));
    check(imports == 3 && worked(p, "W2NEW") && p.qsoCount() == 3, "a logged QSO counts at once");
    p.addQso(qso("K1ABC", "FN42"));
    check(p.qsoCount() == 3, "one the import has is not counted twice");
    p.addQso(qso("W2NEW", "FN30"));
    check(p.qsoCount() == 3, "nor one logged twice");

    // A QSO logged while an import is on its way.
    int at = imports;
    p.importAdifFile(log);
    p.addQso(qso("W3MID", "FM19"));
    check(waitFor([&] { return imports == at + 2; }) && p.qsoCount() == 4 && worked(p, "W3MID") && worked(p, "W2NEW"),
          "a QSO logged during an import survives it and counts once");

    // The import no longer has K1ABC, but the tool logged it.
    at = imports;
    p.importAdifFile(smaller);
    check(waitFor([&] { return imports == at + 1; }) && p.qsoCount() == 4 && worked(p, "K1ABC") && worked(p, "G3ABC"),
          "a smaller import keeps the tool's own QSOs");

    // Two imports at once: the last one wins.
    at = imports;
    p.importAdifFile(other);
    p.importAdifFile(smaller);
    waitFor([&] { return imports > at; });
    QElapsedTimer settle;
    settle.start();
    waitFor([&] { return settle.elapsed() > 300; });
    check(p.qsoCount() == 4 && !worked(p, "N5OTH"), "two imports in a row end with the last one's QSOs");

    // The tool opened before any import.
    DxccColorProvider early;
    early.loadCtyDat(cty);
    int earlyImports = 0;
    QObject::connect(&early, &DxccColorProvider::importFinished, [&](int, int) { ++earlyImports; });
    early.enableWorkedBefore();
    check(early.loadOwnLog(log) == 2 && worked(early, "K1ABC") && early.loadOwnLog(log) == 0,
          "the tool's own log is worked before any import, and is read once");
    early.importAdifFile(log);
    check(waitFor([&] { return earlyImports == 2; }) && early.qsoCount() == 2, "the same log imported adds nothing");

    // Its own log read before the answers were asked for.
    DxccColorProvider late;
    late.loadCtyDat(cty);
    late.loadOwnLog(log);
    check(!worked(late, "K1ABC"), "an own log alone builds no index");
    late.enableWorkedBefore();
    check(worked(late, "K1ABC"), "asking later includes the own log");

    std::printf(failures ? "%d FAILED\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
