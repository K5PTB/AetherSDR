// FT8 Cabrillo driver (E2E-TEST-PLAN row "Cabrillo"): fills Ft8CabrilloLog with QSOs of every contest the tool supports and
// writes what exportText() returns for each to <outdir>/<contest>.log, for tools/ft8-cabrillo/check_cabrillo.py. Pure model code:
// no window, radio or network. The exchanges are the strings the logger passes for each activity (Ft8Contest::logFields).
//   ft8_cabrillo_driver <outdir>
#include "models/Ft8CabrilloLog.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>

using namespace AetherSDR;

struct Contest {
    const char* file;
    const char* name;     // CONTEST:
    const char* sentA;
    const char* rcvdA;
    const char* sentB;
    const char* rcvdB;
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc < 2) {
        std::fprintf(stderr, "usage: ft8_cabrillo_driver <outdir>\n");
        return 2;
    }
    const QDir out(QString::fromLocal8Bit(argv[1]));
    out.mkpath(QStringLiteral("."));
    QTemporaryDir tmp;
    const Contest contests[] = {
        {"na-vhf", "ARRL-VHF-JUN", "FN42", "EM73", "FN42", "DM79"},
        {"eu-vhf", "IARU-REG1-VHF", "59 0001 FN42", "59 0123 JO31", "59 0002 FN42", "59 0007 IO91"},
        {"field-day", "ARRL-FIELD-DAY", "6A SNJ", "1D EMA", "6A SNJ", "32F WWA"},
        {"rtty-roundup", "ARRL-RTTY", "579 NJ", "599 WA", "579 0001", "599 0123"},
        {"ww-digi", "WW-DIGI", "FN42", "JO31", "FN42", "PM95"},
        {"arrl-digi", "ARRL-DIGI", "FN42", "JO31", "FN42", "QF56"},
    };
    // 14.074 MHz FT8 dial + 1500 Hz offset; a VHF dial to see the band name; 7.074 and 1.840
    const quint64 freqs[] = {14075500, 144175000, 7075500, 1841500, 50315000, 1296500000};
    for (const Contest& c : contests) {
        Ft8CabrilloLog log;
        log.setPath(tmp.filePath(QStringLiteral("%1.tsv").arg(QLatin1String(c.file))));
        const QDateTime t0(QDate(2026, 6, 13), QTime(18, 0, 15), QTimeZone::UTC);
        int n = 0;
        for (quint64 f : freqs) {
            QString why;
            const bool a = (n % 2) == 0;
            if (!log.add(f, QStringLiteral("FT8"), t0.addSecs(n * 75), QStringLiteral("W9XYZ%1").arg(n),
                         QString::fromLatin1(a ? c.sentA : c.sentB), QString::fromLatin1(a ? c.rcvdA : c.rcvdB), &why))
                std::fprintf(stderr, "add refused: %s\n", why.toLocal8Bit().constData());
            ++n;
        }
        log.add(14075500, QStringLiteral("FT8"), t0.addSecs(-3600), QStringLiteral("PJ4/K1XX"),
                QString::fromLatin1(c.sentA), QString::fromLatin1(c.rcvdA));   // out of order on purpose: exported oldest first
        Ft8ToolConfig::Contest::Cabrillo h;
        h.location = QStringLiteral("DX");
        h.contest = QString::fromLatin1(c.name);
        h.callsign = QStringLiteral("K1ABC");
        h.categoryOperator = QStringLiteral("SINGLE-OP");
        h.categoryTransmitter = QStringLiteral("ONE");
        h.categoryPower = QStringLiteral("LOW");
        h.categoryAssisted = QStringLiteral("NON-ASSISTED");
        h.categoryBand = QStringLiteral("ALL");
        h.claimedScore = QStringLiteral("123");
        h.operators = QStringLiteral("K1ABC");
        h.club = QStringLiteral("Test Club");
        h.name = QStringLiteral("Test Operator");
        h.address1 = QStringLiteral("1 Test Street");
        h.address2 = QStringLiteral("Testville");
        QFile f(out.filePath(QStringLiteral("%1.log").arg(QLatin1String(c.file))));
        if (!f.open(QIODevice::WriteOnly)) return 3;
        f.write(log.exportText(h, QStringLiteral("K1ABC")).toUtf8());
    }
    return 0;
}
