// FT8 logbook interoperability driver (E2E-TEST-PLAN rows "Log QSO dialog and ADIF", "Cabrillo", "Cloudlog/Wavelog/eQSL").
// Runs our logging code on the same JSON input as WSJT-X's own code (wsjtx_logbook_oracle) and prints, as JSON lines,
// what it makes, for tools/ft8-logbook/compare.py. Everything goes to 127.0.0.1; secrets are in a memory store, never
// the keychain.
//   ft8_logbook_driver adif     <input.json>
//   ft8_logbook_driver cabrillo <input.json>
//   ft8_logbook_driver cloudlog <input.json> <stub-url>     (http://127.0.0.1:<port>)
//   ft8_logbook_driver eqsl     <input.json> <stub-port>    (our eQSL pointed at http://127.0.0.1:<port>/qslcard/importADIF.cfm)
#include "models/Ft8CabrilloLog.h"
#include "models/Ft8Contest.h"
#include "models/Ft8Log.h"
#include "models/Ft8LogSecrets.h"
#include "models/Ft8LogUploads.h"
#include "models/Ft8ToolConfig.h"
#include "models/Ft8QsoLogger.h"

#include "ft8_fake_services.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QTemporaryDir>

#include <cstdio>
#include <memory>

using namespace AetherSDR;

static void out(const QJsonObject& o)
{
    std::printf("%s\n", QJsonDocument(o).toJson(QJsonDocument::Compact).constData());
    std::fflush(stdout);
}

[[noreturn]] static void die(int code, const QString& why)
{
    std::fprintf(stderr, "driver: %s\n", why.toLocal8Bit().constData());
    std::exit(code);
}

static Ft8SpecOp specOp(const QString& name)
{
    static const QMap<QString, Ft8SpecOp> m{
        {"NONE", Ft8SpecOp::None}, {"NA_VHF", Ft8SpecOp::NaVhf}, {"EU_VHF", Ft8SpecOp::EuVhf},
        {"FIELD_DAY", Ft8SpecOp::FieldDay}, {"RTTY", Ft8SpecOp::Rtty}, {"WW_DIGI", Ft8SpecOp::WwDigi},
        {"FOX", Ft8SpecOp::Fox}, {"HOUND", Ft8SpecOp::Hound}, {"ARRL_DIGI", Ft8SpecOp::ArrlDigi}};
    if (name.isEmpty()) return Ft8SpecOp::None;
    if (!m.contains(name)) die(2, "specOp " + name + " is not an activity here");
    return m.value(name);
}

static QDateTime utc(const QString& iso)
{
    const QDateTime dt = QDateTime::fromString(iso, Qt::ISODate);
    if (!dt.isValid()) die(2, "bad time " + iso);
    return dt.toUTC();
}

struct Item {
    Ft8LogQso q;
    bool cabrillo = false;
};

static Item parse(const QJsonObject& o)
{
    auto s = [&o](const char* k) { return o.value(QLatin1String(k)).toString(); };
    Item it;
    Ft8LogQso& q = it.q;
    q.call = s("call"); q.grid = s("grid"); q.mode = s("mode"); q.rptSent = s("rptSent"); q.rptRcvd = s("rptRcvd");
    q.band = s("band"); q.comments = s("comments"); q.name = s("name"); q.myCall = s("myCall"); q.myGrid = s("myGrid");
    q.txPower = s("txPower"); q.operatorCall = s("operatorCall"); q.xSent = s("xSent"); q.xRcvd = s("xRcvd");
    q.propMode = s("propMode"); q.satellite = s("satellite"); q.satMode = s("satMode"); q.freqRx = s("freqRx");
    q.on = utc(s("on"));
    q.off = utc(s("off"));
    q.dialHz = quint64(o.value("dialHz").toDouble());
    q.specOp = specOp(s("specOp"));
    it.cabrillo = o.value("cabrillo").toBool();
    return it;
}

// Waits for a signal-driven flag, pumping events.
static bool waitFor(const std::function<bool()>& done, int ms = 5000) { return Ft8Fake::waitFor(done, ms); }

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc < 3) die(2, "usage: ft8_logbook_driver <adif|cabrillo|cloudlog|eqsl> <input.json> [stub-url|stub-port]");
    const QString mode = QString::fromLocal8Bit(argv[1]);
    QFile in(QString::fromLocal8Bit(argv[2]));
    if (!in.open(QIODevice::ReadOnly)) die(2, "cannot read input");
    const QJsonObject doc = QJsonDocument::fromJson(in.readAll()).object();
    QList<Item> items;
    for (const QJsonValue& v : doc.value("qsos").toArray()) items << parse(v.toObject());
    const QString myCall = doc.value("myCall").toString();

    if (mode == "adif") {
        int i = 0;
        for (const Item& it : items) out({{"i", i++}, {"adif", QString::fromLatin1(Ft8Log::qsoToAdif(it.q))}});
    } else if (mode == "cabrillo") {
        Ft8CabrilloLog log;      // no path: in memory, nothing written
        int i = 0;
        for (const Item& it : items) {
            if (!it.cabrillo) { ++i; continue; }
            const Ft8LogQso& q = it.q;
            // Ft8CabrilloLog has no dupe(): the oracle's answer has nothing to be compared with.
            const bool added = log.add(q.dialHz, q.mode, q.off, q.call, q.xSent, q.xRcvd);
            out({{"i", i++}, {"added", added}});
        }
        Ft8ToolConfig::Contest::Cabrillo h;
        h.location = QStringLiteral("DX"); h.contest = QStringLiteral("E2E-TEST"); h.callsign = myCall;
        h.categoryOperator = QStringLiteral("SINGLE-OP"); h.categoryTransmitter = QStringLiteral("ONE");
        h.categoryPower = QStringLiteral("LOW"); h.categoryAssisted = QStringLiteral("NON-ASSISTED");
        h.categoryBand = QStringLiteral("ALL"); h.claimedScore = QStringLiteral("0");
        h.operators = myCall; h.club = QStringLiteral("Test Club"); h.name = QStringLiteral("Test Operator");
        h.address1 = QStringLiteral("1 Test Street"); h.address2 = QStringLiteral("Testville, TS 00000");
        out({{"export", log.qsoLines(myCall)}, {"count", log.count()}, {"exportText", log.exportText(h, myCall)}});
    } else if (mode == "cloudlog" || mode == "eqsl") {
        if (argc < 4) die(2, mode + " needs the stub " + (mode == "eqsl" ? "port" : "URL"));
        QString url;
        if (mode == "cloudlog") {
            url = QString::fromLocal8Bit(argv[3]);
            if (!url.startsWith(QLatin1String("http://127.0.0.1:"))) die(4, "refusing: the stub URL must be http://127.0.0.1:<port>");
        } else {
            const int port = QString::fromLocal8Bit(argv[3]).toInt();
            if (port <= 0 || port > 65535) die(4, "refusing: no stub port");
            url = QStringLiteral("http://127.0.0.1:%1/qslcard/importADIF.cfm").arg(port);
        }
        QTemporaryDir dir;
        auto* store = new Ft8Fake::MemoryStore;      // never the real keychain
        Ft8LogSecrets secrets{std::shared_ptr<IKiwiSdrCredentialStore>(store)};
        const QJsonObject cl = doc.value("cloudlog").toObject();
        secrets.setCloudlogApiKey(cl.value("key").toString());
        secrets.setEqslPassword(QStringLiteral("e2e-test-pw"));
        Ft8ToolConfig::Logging cfg;
        cfg.addToAppLog = false;
        cfg.n1mm = false;
        if (mode == "cloudlog") {
            cfg.cloudlog = true;
            cfg.cloudlogUrl = url;
            cfg.cloudlogStationId = cl.value("stationId").toInt(1);
        } else {
            cfg.eqsl = true;
            cfg.eqslUser = QStringLiteral("E2ETESTUSER");
            cfg.eqslNick = doc.value("eqslNick").toString();
        }
        Ft8QsoLogger logger;
        logger.setConfig(cfg);
        logger.setLogDir(dir.path());
        logger.setSecrets(&secrets);
        if (mode == "eqsl") logger.eqsl()->setEndpoint(QUrl(url));
        int done = 0;
        QString failure;
        const QObject* sig = mode == "cloudlog" ? static_cast<QObject*>(logger.cloudlog()) : static_cast<QObject*>(logger.eqsl());
        if (mode == "cloudlog") {
            QObject::connect(logger.cloudlog(), &Ft8Cloudlog::uploadDone, [&] { ++done; });
            QObject::connect(logger.cloudlog(), &Ft8Cloudlog::uploadFailed, [&](const QString& w) { failure = w; ++done; });
        } else {
            QObject::connect(logger.eqsl(), &Ft8Eqsl::uploadDone, [&] { ++done; });
            QObject::connect(logger.eqsl(), &Ft8Eqsl::uploadFailed, [&](const QString& w) { failure = w; ++done; });
        }
        (void)sig;
        int i = 0;
        for (const Item& it : items) {
            const int before = done;
            logger.accept(it.q);
            // our eQSL aborts an upload still in progress: wait for each reply before the next
            if (!waitFor([&] { return done > before; })) die(3, "no reply for QSO " + QString::number(i));
            out({{"i", i++}, {"sent", failure.isEmpty()}, {"note", failure}});
            failure.clear();
        }
    } else {
        die(2, "unknown mode " + mode);
    }
    return 0;
}
