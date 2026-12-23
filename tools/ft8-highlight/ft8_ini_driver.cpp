// FT8 WSJT-X.ini import driver (E2E-TEST-PLAN row "Import from WSJT-X"): runs Ft8WsjtxImport::scan on a scratch COPY of a
// WSJT-X.ini for every configuration, accepts the rows of the three binary values (DecodeHighlighting, the frequency list,
// stations), applies them to a default config and prints the resulting rules, frequency list and stations as JSON lines, for
// tools/ft8-highlight/compare_ini.py. Prints nothing else of the file. The configurations are labeled "current", "alt1", ...
// (alternatives in name order), never by name.
//   ft8_ini_driver <copy-of-WSJT-X.ini>
#include "models/Ft8ToolConfig.h"
#include "models/Ft8WsjtxImport.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cstdio>

using namespace AetherSDR;

static void out(const QJsonObject& o)
{
    std::printf("%s\n", QJsonDocument(o).toJson(QJsonDocument::Compact).constData());
    std::fflush(stdout);
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc < 2) { std::fprintf(stderr, "usage: ft8_ini_driver <copy-of-WSJT-X.ini>\n"); return 2; }
    const QString path = QString::fromLocal8Bit(argv[1]);
    QString error;
    const QStringList names = Ft8WsjtxImport::configurations(path, &error);
    if (names.isEmpty()) { std::fprintf(stderr, "driver: %s\n", error.toLocal8Bit().constData()); return 3; }
    QStringList alts = names.mid(1);
    alts.sort();
    for (int c = 0; c < names.size(); ++c) {
        const QString name = c == 0 ? names.first() : alts.at(c - 1);
        const QString label = c == 0 ? QStringLiteral("current") : QStringLiteral("alt%1").arg(c);
        const Ft8ToolConfig base;
        const Ft8WsjtxImport::Scan scan = Ft8WsjtxImport::scan(path, name, base, false);
        if (!scan.ok) { std::fprintf(stderr, "driver: scan failed for %s\n", label.toLocal8Bit().constData()); return 3; }
        QList<Ft8WsjtxImport::Item> accepted;
        QJsonArray rows;
        for (const auto& i : scan.items) {
            const bool mine = i.id == QLatin1String("Configuration/DecodeHighlighting")
                              || i.id.startsWith(QLatin1String("Configuration/FrequenciesForRegionModes"))
                              || i.id == QLatin1String("Configuration/stations");
            if (!mine) continue;
            rows.append(QJsonObject{{"id", i.id}, {"readable", i.readable}, {"hasApply", bool(i.apply)}, {"details", i.details.size()}});
            if (i.readable && i.apply) accepted.append(i);
        }
        Ft8ToolConfig result = base;
        Ft8WsjtxImport::apply(result, accepted);
        QJsonArray rules;
        for (const auto& r : result.highlight.rules)
            rules.append(QJsonObject{{"key", r.key}, {"enabled", r.enabled}, {"color", r.color}});
        QJsonArray freqs;
        for (const auto& f : result.frequencies.list)
            freqs.append(QJsonObject{{"hz", double(f.hz)}, {"mode", f.mode}, {"region", f.region}, {"description", f.description},
                                     {"source", f.source}, {"start", f.start.isValid() ? f.start.toUTC().toString(Qt::ISODate) : QString()},
                                     {"end", f.end.isValid() ? f.end.toUTC().toString(Qt::ISODate) : QString()}, {"preferred", f.preferred}});
        QJsonArray stations;
        for (const auto& s : result.frequencies.stations)
            stations.append(QJsonObject{{"band", s.band}, {"offset", double(s.offsetHz)}, {"antenna", s.antenna}});
        out({{"configuration", label}, {"rows", rows}, {"rules", rules}, {"frequencies", freqs}, {"stations", stations}});
    }
    return 0;
}
