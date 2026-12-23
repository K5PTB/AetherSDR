// FT8/FT4 tool: PSK Reporter spot packets (E2E-TEST-PLAN 6), checked by an independent decoder. Our spotter sends three spots
// with known values to 127.0.0.1:<port> ONLY (never the real server), and this prints what it was given as JSON lines;
// Wireshark's IPFIX dissector (tshark, capturing loopback) decodes the datagrams for comparison (compare.py).
// Usage: ft8_psk_driver <port>
#include "models/Ft8ReceiveModel.h"
#include "models/Ft8ToolConfig.h"
#include "models/Ft8PskReporterSpotter.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#include <cstdio>
#include <cstdlib>

using namespace AetherSDR;

static void out(const QJsonObject& o)
{
    std::printf("%s\n", QJsonDocument(o).toJson(QJsonDocument::Compact).constData());
    std::fflush(stdout);
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    Ft8ToolConfig::PskReporter c;
    c.enabled = true;
    c.host = QStringLiteral("127.0.0.1");
    c.port = QString(argv[1]).toInt();
    if (c.host != QLatin1String("127.0.0.1") || c.port == Ft8ToolConfig::PskReporter::kDefaultPort) std::abort();   // never the real server
    Ft8PskReporterSpotter spotter;
    QObject::connect(&spotter, &Ft8PskReporterSpotter::error, [](const QString& e) { out({{"error", e}}); });
    spotter.setConfig(c);
    spotter.setLocalStation(QStringLiteral("K5PTB"), QStringLiteral("EM10"), QStringLiteral("Dummy load"), QStringLiteral("FLEX-6500"));
    spotter.setProgramInfo(QStringLiteral("AetherSDR e2e FT8 (jt9)"));   // the window sets "AetherSDR <version> FT8 (jt9)"
    out({{"receiver", "K5PTB"}, {"locator", "EM10"}, {"software", "AetherSDR e2e FT8 (jt9)"}, {"antenna", "Dummy load"}, {"rig", "FLEX-6500"}});
    spotter.start();
    const qint64 slot = QDateTime::currentMSecsSinceEpoch() / 15000 * 15000;
    struct S { const char* msg; const char* call; const char* grid; double dial; int hz; int snr; const char* mode; };
    const S spots[] = {
        {"CQ W1AW FN31", "W1AW", "FN31", 14.074, 1234, -11, "FT8"},
        {"K5PTB JA1XYZ PM95", "JA1XYZ", "PM95", 14.074, 2011, 3, "FT8"},
        {"CQ DL1ABC JO62", "DL1ABC", "JO62", 7.0475, 800, -20, "FT4"},
    };
    for (const S& s : spots) {
        Ft8Decode d;
        d.mode = QString::fromLatin1(s.mode);
        d.slotStartMs = slot;
        d.slotUtc = QDateTime::fromMSecsSinceEpoch(slot, QTimeZone::UTC).toString(QStringLiteral("hhmmss")).toInt();
        d.dialMhz = s.dial;
        d.hz = s.hz;
        d.snr = s.snr;
        d.message = QString::fromLatin1(s.msg);
        spotter.addDecode(d, d.mode);
        out({{"sender", s.call}, {"locator", s.grid}, {"frequencyHz", double(qRound64(s.dial * 1e6) + s.hz)}, {"snr", s.snr},
             {"mode", s.mode}, {"flowStartSeconds", double(slot / 1000)}});
    }
    QTimer::singleShot(300, [&] { spotter.flush(); });
    QTimer::singleShot(1500, [&] { spotter.stop(); QTimer::singleShot(200, &app, &QCoreApplication::quit); });
    return app.exec();
}
