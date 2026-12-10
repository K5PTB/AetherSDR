// The FT8/FT4 tool's bridge surface (sprint item 17): `get ft8`, `ft8 replay` and `ft8 inject`.
//
// Socket-free: requests go through the production parser and dispatcher via handleLine, the server is never
// started, no radio is constructed, and the three handlers MainWindow would supply are fakes that record what
// they were asked. Nothing here can key a transmitter.
#include "TestSettingsProfile.h"
#include "core/AutomationServer.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>

#include <cstdio>

namespace AetherSDR {
class AutomationServerTestAccess
{
public:
    static QJsonObject request(AutomationServer& server, const QByteArray& line)
    {
        return server.handleLine(line, nullptr);
    }
};
}

using AetherSDR::AutomationServer;
using Access = AetherSDR::AutomationServerTestAccess;

namespace {
int failures = 0;
void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}
QJsonObject ask(AutomationServer& s, const char* line) { return Access::request(s, QByteArray(line)); }
bool okReply(const QJsonObject& r) { return r.value(QStringLiteral("ok")).toBool(); }
QString errorOf(const QJsonObject& r) { return r.value(QStringLiteral("error")).toString(); }
}

int main(int argc, char** argv)
{
    TestSettingsProfile profile(QStringLiteral("automation-ft8-verb"));
    if (!profile.isValid()) return 1;
    QCoreApplication app(argc, argv);

    AutomationServer server;   // never start()ed

    // No window: every part says so, and keeps the bridge up.
    check(!okReply(ask(server, "get ft8")) && errorOf(ask(server, "get ft8")).contains(QLatin1String("not open")),
          "get ft8 with no FT8 window: not open");
    check(!okReply(ask(server, "ft8 inject \"CQ K1ABC FN42\"")) && errorOf(ask(server, "ft8 inject \"CQ K1ABC FN42\"")).contains(QLatin1String("not open")),
          "ft8 inject with no FT8 window: not open");
    check(!okReply(ask(server, "ft8 replay /tmp/x.wav")), "ft8 replay with no FT8 window is refused");

    QString gotSelector;
    int gotLimit = -1, snapshots = 0;
    server.setFt8SnapshotHandler([&](const QString& selector, int limit) {
        gotSelector = selector;
        gotLimit = limit;
        ++snapshots;
        return QJsonObject{{QStringLiteral("window"), QJsonObject{{QStringLiteral("open"), true}}}};
    });
    QString gotPath;
    bool gotAll = false;
    int replays = 0;
    server.setFt8ReplayHandler([&](const QString& path, bool all) {
        gotPath = path;
        gotAll = all;
        ++replays;
        return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("started"), true}};
    });
    QString gotMessage;
    int gotSnr = 0, gotHz = 0, injects = 0;
    double gotDt = 0;
    bool gotNext = false;
    server.setFt8InjectHandler([&](const QString& m, int snr, double dt, int hz, bool next) {
        gotMessage = m;
        gotSnr = snr;
        gotDt = dt;
        gotHz = hz;
        gotNext = next;
        ++injects;
        return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("simulated"), true}};
    });

    // get ft8
    QJsonObject r = ask(server, "get ft8");
    check(okReply(r) && r.value(QStringLiteral("model")).toString() == QLatin1String("ft8")
              && r.value(QStringLiteral("ft8")).toObject().value(QStringLiteral("window")).toObject().value(QStringLiteral("open")).toBool(),
          "get ft8: the snapshot under `ft8`");
    check(gotSelector.isEmpty() && gotLimit == 50, "...with no selector and the default limit of 50");
    r = ask(server, "get ft8 decodes limit=7");
    check(okReply(r) && gotSelector == QLatin1String("decodes") && gotLimit == 7, "get ft8 decodes limit=7");
    r = ask(server, "get ft8 limit=3 slots");
    check(okReply(r) && gotSelector == QLatin1String("slots") && gotLimit == 3, "limit= may come before the selector");
    for (const char* sel : {"qso", "tx", "config", "slots"}) {
        const QByteArray line = QByteArray("get ft8 ") + sel;
        check(okReply(Access::request(server, line)) && gotSelector == QLatin1String(sel), sel);
    }
    const int before = snapshots;
    check(!okReply(ask(server, "get ft8 bogus")) && !okReply(ask(server, "get ft8 decodes limit=0"))
              && !okReply(ask(server, "get ft8 decodes limit=x")) && snapshots == before,
          "an unknown selector or a bad limit is refused before the window is asked");
    r = Access::request(server, QByteArray("{\"cmd\":\"get\",\"model\":\"ft8\",\"selector\":\"tx\"}"));
    check(okReply(r) && gotSelector == QLatin1String("tx"), "the JSON form works");
    server.setFt8SnapshotHandler([](const QString&, int) { return QJsonObject{{QStringLiteral("error"), QStringLiteral("the FT8/FT4 window is not open")}}; });
    check(!okReply(ask(server, "get ft8")) && errorOf(ask(server, "get ft8")).contains(QLatin1String("not open")),
          "a snapshot handler's error becomes an error reply");
    server.setFt8SnapshotHandler([&](const QString& selector, int limit) { gotSelector = selector; gotLimit = limit; ++snapshots; return QJsonObject{}; });

    // ft8 inject
    r = ask(server, "ft8 inject \"CQ K1ABC FN42\" --snr -3 --dt 0.4 --hz 1200 --slot next");
    check(okReply(r) && injects == 1 && gotMessage == QLatin1String("CQ K1ABC FN42") && gotSnr == -3 && gotDt == 0.4 && gotHz == 1200 && gotNext,
          "ft8 inject: message and options reach the handler");
    r = ask(server, "ft8 inject \"CQ K1ABC FN42\"");
    check(okReply(r) && gotSnr == -10 && gotHz == -1 && !gotNext, "...defaults: snr -10, the Rx offset (-1), this slot");
    r = Access::request(server, QByteArray("{\"cmd\":\"ft8\",\"action\":\"inject\",\"value\":\"\\\"K5PTB W1AW FN31\\\" --snr -8\"}"));
    check(okReply(r) && gotMessage == QLatin1String("K5PTB W1AW FN31") && gotSnr == -8, "...and the JSON form");
    const int n = injects;
    check(!okReply(ask(server, "ft8 inject")) && !okReply(ask(server, "ft8 inject \"CQ\" --snr 99")) && injects == n,
          "a missing message or a bad option never reaches the handler");

    // ft8 replay
    r = ask(server, "ft8 replay /data/ft8/save/261210_120000.wav --all");
    check(okReply(r) && replays == 1 && gotPath == QLatin1String("/data/ft8/save/261210_120000.wav") && gotAll, "ft8 replay <path> --all");
    r = ask(server, "ft8 replay /data/ft8/save");
    check(okReply(r) && !gotAll && gotPath == QLatin1String("/data/ft8/save"), "ft8 replay <folder>");
    check(!okReply(ask(server, "ft8 replay")) && !okReply(ask(server, "ft8 bogus")) && !okReply(ask(server, "ft8")),
          "no path, an unknown action, or none is refused");

    // Neither verb needs TX permission (they cannot key); `get` is read-only; observe-only mode refuses the verb.
    check(okReply(ask(server, "ft8 inject \"CQ K1ABC FN42\"")), "inject works without TX permission (setTxAllowed is false)");
    server.setReadOnly(true);
    const int sn = snapshots, in = injects, rp = replays;
    check(okReply(ask(server, "get ft8 qso")) && snapshots == sn + 1, "observe-only: get ft8 still answers");
    r = ask(server, "ft8 inject \"CQ K1ABC FN42\"");
    check(!okReply(r) && errorOf(r).contains(QLatin1String("read-only")) && injects == in, "observe-only: ft8 inject is refused");
    r = ask(server, "ft8 replay /x/261210_120000.wav");
    check(!okReply(r) && errorOf(r).contains(QLatin1String("read-only")) && replays == rp, "observe-only: ft8 replay is refused");
    server.setReadOnly(false);

    // The registry lists it.
    const QJsonObject verbs = ask(server, "verbs");
    bool listed = false;
    for (const QJsonValue& v : verbs.value(QStringLiteral("verbs")).toArray())
        listed = listed || v.toObject().value(QStringLiteral("name")).toString() == QLatin1String("ft8");
    check(listed, "verbs lists ft8");

    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
