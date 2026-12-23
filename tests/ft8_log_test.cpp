// FT8 PoC logging (sprint item 12f): the ADIF record against WSJT-X's QSOToADIF (logbook.cpp:77-181, worked
// out by hand below), the prompt / auto-log / neither decision, the Log QSO dialog's defaults, the log file,
// worked-before, the logger's steps in WSJT-X's order, the Cloudlog / Wavelog and eQSL requests, and that no
// secret reaches the saved config. Every socket is on 127.0.0.1; no real service is contacted and the real
// keychain is never touched.

#include "ft8_fake_services.h"
#include "core/AdifParser.h"
#include "core/DxccColorProvider.h"
#include "models/Ft8CabrilloLog.h"
#include "models/Ft8Log.h"
#include "models/Ft8LogSecrets.h"
#include "models/Ft8LogUploads.h"
#include "models/Ft8PocConfig.h"
#include "models/Ft8QsoLogger.h"
#include "models/Ft8QsoSequencer.h"
#include "models/Ft8UdpServer.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkDatagram>
#include <QTemporaryDir>
#include <QUdpSocket>
#include <QUrl>
#include <QUrlQuery>

#include <cstdio>

using namespace AetherSDR;
using Ft8Fake::settle;
using Ft8Fake::waitFor;

namespace {
// A folder that cannot be created on any platform: it would sit under a regular file.
// (/dev/null/x is POSIX only: on Windows it is C:\dev\null\x, which can be made.)
QString underAFile(const QTemporaryDir& dir)
{
    QFile blocker(dir.filePath(QStringLiteral("blocker")));
    if (blocker.open(QIODevice::WriteOnly)) blocker.write("x");
    return dir.filePath(QStringLiteral("blocker/x"));
}


int g_failures = 0;

void check(bool ok, const char* name)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", name);
    g_failures += !ok;
}

QDateTime utc(int y, int mo, int d, int h, int mi, int s)
{
    return QDateTime(QDate(y, mo, d), QTime(h, mi, s), QTimeZone::UTC);
}

Ft8LogQso sampleQso()
{
    Ft8LogQso q;
    q.call = QStringLiteral("K1ABC");
    q.grid = QStringLiteral("FN42");
    q.mode = QStringLiteral("FT8");
    q.rptSent = QStringLiteral("-05");
    q.rptRcvd = QStringLiteral("-10");
    q.on = utc(2026, 12, 10, 15, 23, 45);
    q.off = utc(2026, 12, 10, 15, 24, 30);
    q.band = QStringLiteral("20m");
    q.dialHz = 14075500;   // the dial 14.074 plus the Tx offset 1500, as WSJT-X logs it
    q.myCall = QStringLiteral("K5PTB");
    q.myGrid = QStringLiteral("EM13");
    return q;
}

// ---- the record -------------------------------------------------------------------------

void adif()
{
    Ft8LogQso q = sampleQso();
    // logbook.cpp:86-113 in order; "<freq:9>14.075500" is dial/1e6 to six places; no tx_pwr, comment, name,
    // operator, prop_mode, sat_*, freq_rx, stx or srx while those are empty (:106-146).
    check(Ft8Log::qsoToAdif(q)
              == "<call:5>K1ABC <gridsquare:4>FN42 <mode:3>FT8 <rst_sent:3>-05 <rst_rcvd:3>-10 <qso_date:8>20261210 "
                 "<time_on:6>152345 <qso_date_off:8>20261210 <time_off:6>152430 <band:3>20m <freq:9>14.075500 "
                 "<station_callsign:5>K5PTB <my_gridsquare:4>EM13",
          "ADIF: the required fields, in logbook.cpp's order and with its lengths");

    q.mode = QStringLiteral("FT4");
    check(Ft8Log::qsoToAdif(q).contains("<mode:4>MFSK <submode:3>FT4 <rst_sent"),
          "ADIF: FT4 is MFSK with submode FT4 (logbook.cpp:92-95)");

    q = sampleQso();
    q.txPower = QStringLiteral("50");
    q.comments = QStringLiteral("FT8  Sent: -05  Rcvd: -10");
    q.name = QStringLiteral("Bob");
    q.operatorCall = QStringLiteral("K5ABC");
    q.propMode = QStringLiteral("SAT");
    q.satellite = QStringLiteral("AO-91");
    q.satMode = QStringLiteral("B");
    q.freqRx = QStringLiteral("14.0741");
    check(Ft8Log::qsoToAdif(q)
              == "<call:5>K1ABC <gridsquare:4>FN42 <mode:3>FT8 <rst_sent:3>-05 <rst_rcvd:3>-10 <qso_date:8>20261210 "
                 "<time_on:6>152345 <qso_date_off:8>20261210 <time_off:6>152430 <band:3>20m <freq:9>14.075500 "
                 "<station_callsign:5>K5PTB <my_gridsquare:4>EM13 <tx_pwr:2>50 <comment:25>FT8  Sent: -05  Rcvd: -10 "
                 "<name:3>Bob <operator:5>K5ABC <prop_mode:3>SAT <sat_name:5>AO-91 <sat_mode:1>B <freq_rx:7>14.0741",
          "ADIF: the optional fields follow in the order tx_pwr, comment, name, operator, prop_mode, sat_name, sat_mode, freq_rx");

    q = sampleQso();
    q.grid.clear();
    q.myGrid.clear();
    check(Ft8Log::qsoToAdif(q).contains("<gridsquare:0> <mode") && !Ft8Log::qsoToAdif(q).contains("my_gridsquare"),
          "ADIF: an empty gridsquare is still written (:87), an empty my_gridsquare is not (:109)");

    q = sampleQso();
    q.xSent = QStringLiteral("599 123");
    q.xRcvd = QStringLiteral("599 456");
    check(Ft8Log::qsoToAdif(q).endsWith("<stx:3>123 <srx:3>456"),
          "ADIF: the exchange's serial numbers become stx and srx (:114-143, :144-156)");

    check(Ft8Log::loggedAdifText("<call:1>X")
              == QByteArray("\n<adif_ver:5>3.1.0\n<programid:9>AetherSDR\n<EOH>\n<call:1>X <EOR>"),
          "Logged ADIF text: MessageClient.cpp:675 with our program id");
}

void decision()
{
    Ft8PocConfig::Logging l;
    check(l.promptToLog == false && l.autoLog && l.contestingOnly,
          "the stored defaults are PromptToLog off, AutoLog on, ContestingOnly on (Configuration.cpp:2608-2610)");
    check(Ft8Log::decide(l) == Ft8Log::Action::Prompt,
          "defaults: a completed QSO opens the dialog (AutoLog is on, but ContestingOnly blocks the silent log, logqso.cpp:353)");
    l.contestingOnly = false;
    check(Ft8Log::decide(l) == Ft8Log::Action::Auto, "AutoLog on and Contesting only off: logged without the dialog");
    l.promptToLog = true;
    check(Ft8Log::decide(l) == Ft8Log::Action::Auto, "...Prompt on as well: AutoLog still wins, as in initLogQSO");
    l.autoLog = false;
    check(Ft8Log::decide(l) == Ft8Log::Action::Prompt, "Prompt only: the dialog");
    l.promptToLog = false;
    check(Ft8Log::decide(l) == Ft8Log::Action::None, "neither: nothing is logged (mainwindow.cpp:8113 never starts the timer)");
}

void dialogDefaults()
{
    Ft8QsoComplete c;
    c.dxCall = QStringLiteral("K1ABC");
    c.dxGrid = QStringLiteral("FN42AB");
    c.rptSent = QStringLiteral("-05");
    c.rptRcvd = QStringLiteral("-10");
    c.on = utc(2026, 12, 10, 15, 23, 45);
    c.off = utc(2026, 12, 10, 15, 24, 30);
    Ft8PocConfig::Logging l;
    auto make = [&] { return Ft8Log::initialQso(c, QStringLiteral("FT8"), 14075500, QStringLiteral("20m"),
                                                 QStringLiteral("K5PTB"), QStringLiteral("EM13"), l); };
    Ft8LogQso q = make();
    check(q.grid == QLatin1String("FN42AB") && q.comments.isEmpty() && q.mode == QLatin1String("FT8")
              && q.operatorCall.isEmpty() && q.band == QLatin1String("20m") && q.dialHz == 14075500,
          "defaults: the 6-digit grid, no comment, no operator");
    l.log4DigitGrids = true;
    check(make().grid == QLatin1String("FN42"), "Log 4-digit grids shortens it (logqso.cpp:230)");
    c.dxGrid.clear();
    check(make().grid.isEmpty(), "no grid stays empty...");
    l.zz00 = true;
    check(make().grid == QLatin1String("ZZ00"), "...unless Fill missing grids with 'ZZ00' (:235)");
    l.reportInComments = true;
    check(make().comments == QLatin1String("FT8  Sent: -05  Rcvd: -10"),
          "dB reports to comments: mode, two spaces, Sent:, two spaces, Rcvd: (:262-268)");
    c.rptRcvd.clear();
    check(make().comments == QLatin1String("FT8  Sent: -05"), "...an empty report is left out");
    l.logAsRtty = true;
    check(make().mode == QLatin1String("FT8"), "Convert mode to RTTY leaves FT8 alone (it applies to JT9 only, :270)");
    l.opCall = QStringLiteral("K5ABC");
    check(make().operatorCall == QLatin1String("K5ABC"), "Op Call fills the operator (:280)");

    l = {};
    l.remember.saveTxPower = true;
    l.remember.txPower = QStringLiteral("50");
    l.remember.saveComments = true;
    l.remember.comments = QStringLiteral("QSL via LoTW");
    l.remember.savePropMode = true;
    l.remember.propMode = QStringLiteral("SAT");
    l.remember.saveSatellite = true;
    l.remember.satellite = QStringLiteral("AO-91");
    l.remember.saveSatMode = true;
    l.remember.satMode = QStringLiteral("B");
    q = make();
    check(q.txPower == QLatin1String("50") && q.comments == QLatin1String("QSL via LoTW") && q.propMode == QLatin1String("SAT")
              && q.satellite == QLatin1String("AO-91") && q.satMode == QLatin1String("B"),
          "Retain: Tx power, comments, propagation mode and the satellite fields come back");
    l.remember.savePropMode = false;
    q = make();
    check(q.propMode.isEmpty() && q.satellite.isEmpty() && q.satMode.isEmpty(),
          "...the satellite fields are dropped when the propagation mode is not SAT (logqso.cpp:430)");

    Ft8PocConfig::Logging::Remember r;
    r.saveComments = false;
    q.comments = QStringLiteral("x");
    q.txPower = QStringLiteral("100");
    Ft8Log::remember(r, q);
    check(r.txPower == QLatin1String("100") && r.comments.isEmpty(),
          "storeSettings: the Tx power is kept always, the comment only when Retain is on (:155-160)");
}

// ---- the file and worked-before ----------------------------------------------------------------

void logFile()
{
    QTemporaryDir dir;
    const QString path = Ft8Log::logFilePath(dir.filePath(QStringLiteral("ft8")));
    check(path.endsWith(QLatin1String("/ft8/wsjtx_log.adi")), "the log is wsjtx_log.adi in the folder it is given");
    QString err;
    const QDateTime now = utc(2026, 12, 10, 15, 30, 0);
    check(Ft8Log::appendToLog(path, "<call:1>A", now, QStringLiteral("1.2"), &err), "append creates the folder and the file");
    check(Ft8Log::appendToLog(path, "<call:1>B", now, QStringLiteral("1.2"), &err), "...and appends");
    QFile f(path);
    f.open(QIODevice::ReadOnly | QIODevice::Text);   // CRLF on Windows, as WSJT-X writes it
    const QByteArray text = f.readAll();
    check(text == "ADIF Export\n<adif_ver:5>3.1.1\n<created_timestamp:15>20261210 153000\n<programid:9>AetherSDR\n"
                  "<programversion:3>1.2\n<eoh>\n<call:1>A <eor>\n<call:1>B <eor>\n",
          "one header (WorkedBefore.cpp:457-467), then each record and ' <eor>' (:476)");
    QString bad;
    check(!Ft8Log::appendToLog(underAFile(dir) + QStringLiteral("/wsjtx_log.adi"), "x", now, QStringLiteral("1"), &bad)
              && !bad.isEmpty(),
          "an unwritable path is reported with its reason");
}

// ---- the logger's steps -----------------------------------------------------------------

struct UdpPeer {
    QUdpSocket socket;
    QList<QByteArray> got;
    UdpPeer()
    {
        socket.bind(QHostAddress::LocalHost, 0);
        QObject::connect(&socket, &QUdpSocket::readyRead, [this] {
            while (socket.hasPendingDatagrams()) got.append(socket.receiveDatagram().data());
        });
    }
    int count(quint32 type) const
    {
        int n = 0;
        for (const QByteArray& d : got) {
            QDataStream ds(d);
            quint32 m, s, t = 999;
            ds >> m >> s >> t;
            n += t == type;
        }
        return n;
    }
};

void loggerSteps()
{
    QTemporaryDir dir;
    UdpPeer server, n1mm;
    Ft8Fake::HttpServer cloud, eqsl;
    Ft8Fake::MemoryStore* store = new Ft8Fake::MemoryStore;
    Ft8LogSecrets secrets{std::shared_ptr<IKiwiSdrCredentialStore>(store)};
    secrets.setCloudlogApiKey(QStringLiteral("cl-key-123"));
    secrets.setEqslPassword(QStringLiteral("pw&1+2"));

    Ft8UdpServer udp;
    Ft8PocConfig::Network nw;
    nw.udpServer = QStringLiteral("127.0.0.1");
    nw.udpPort = server.socket.localPort();
    udp.setConfig(nw);
    udp.start();

    Ft8QsoLogger logger;
    logger.setLogDir(dir.path());
    logger.setUdp(&udp);
    logger.setSecrets(&secrets);
    logger.eqsl()->setEndpoint(QUrl(eqsl.url() + QStringLiteral("/qslcard/importADIF.cfm")));
    QString fileAtWorked;
    int worked = 0;
    logger.setWorkedSink([&](const Ft8LogQso&) {
        ++worked;
        QFile f(logger.logPath());
        f.open(QIODevice::ReadOnly);
        fileAtWorked = QString::fromLatin1(f.readAll());
    });

    Ft8PocConfig::Logging cfg;   // every group off
    logger.setConfig(cfg);
    const Ft8LogQso q = sampleQso();
    check(logger.accept(q), "accept: the QSO is logged");
    check(worked == 1 && fileAtWorked.contains(QLatin1String("<call:5>K1ABC")),
          "step 2 (worked-before) happens after step 1: the record is already in the file");
    check(waitFor([&] { return server.count(5) == 1 && server.count(12) == 1; }),
          "step 3: QSO Logged and Logged ADIF go to the UDP server");
    settle();
    check(cloud.requests.isEmpty() && eqsl.requests.isEmpty() && n1mm.got.isEmpty(),
          "with every group off, nothing is uploaded or broadcast");

    // The secondary UDP server: ADIF + " <eor>", to the address and port.
    cfg.n1mm = true;
    cfg.n1mmServer = QStringLiteral("127.0.0.1");
    cfg.n1mmPort = n1mm.socket.localPort();
    logger.setConfig(cfg);
    logger.accept(q);
    check(waitFor([&] { return !n1mm.got.isEmpty(); }) && n1mm.got.first() == Ft8Log::qsoToAdif(q) + " <eor>",
          "step 4: the secondary UDP server gets the ADIF and ' <eor>' in one datagram (mainwindow.cpp:10635)");
    cfg.n1mmPort = 0;
    logger.setConfig(cfg);
    const int before = n1mm.got.size();
    logger.accept(q);
    settle();
    check(n1mm.got.size() == before, "...and nothing when its port is 0");

    // Cloudlog: only when its group is on.
    cfg.n1mm = false;
    cfg.cloudlog = true;
    cfg.cloudlogUrl = cloud.url();
    cfg.cloudlogStationId = 7;
    logger.setConfig(cfg);
    logger.accept(q);
    check(waitFor([&] { return cloud.requests.size() == 1; }), "step 5: Cloudlog gets one upload when enabled");
    if (!cloud.requests.isEmpty()) {
        const Ft8Fake::Request& r = cloud.requests.first();
        const QJsonObject body = QJsonDocument::fromJson(r.body).object();
        check(r.method == "POST" && r.target == "/index.php/api/qso"
                  && r.headers.value("content-type") == "application/json"
                  && r.headers.value("user-agent").startsWith("AetherSDR"),
              "Cloudlog: POST {url}/index.php/api/qso, JSON, a User-Agent (Cloudlog.cpp:57-62)");
        check(body.value("key").toString() == QLatin1String("cl-key-123") && body.value("station_profile_id").toString() == QLatin1String("7")
                  && body.value("type").toString() == QLatin1String("adif")
                  && body.value("string").toString() == QString::fromLatin1(Ft8Log::qsoToAdif(q) + "<eor>"),
              "...with key, station_profile_id, type 'adif' and the ADIF plus '<eor>' as the string (:50-55)");
    }

    // eQSL.
    cfg.cloudlog = false;
    cfg.eqsl = true;
    cfg.eqslUser = QStringLiteral("K5PTB");
    cfg.eqslNick = QStringLiteral("Home");
    logger.setConfig(cfg);
    eqsl.response = "<html>Result: 1 out of 1 records added</html>";
    logger.accept(q);
    check(waitFor([&] { return eqsl.requests.size() == 1; }), "eQSL gets one upload when enabled");
    if (!eqsl.requests.isEmpty()) {
        const Ft8Fake::Request& r = eqsl.requests.first();
        const QUrl url(QStringLiteral("http://x") + QString::fromLatin1(r.target));
        const QString data = QUrlQuery(url).queryItemValue(QStringLiteral("ADIFdata"), QUrl::FullyDecoded);
        check(r.method == "GET" && url.path() == QLatin1String("/qslcard/importADIF.cfm"), "eQSL: a GET of importADIF.cfm (eqsl.cpp:78-95)");
        check(data == QLatin1String("<ADIF_VER:5>2.1.9<EQSL_USER:5>K5PTB<EQSL_PSWD:6>pw&1+2<PROGRAMID:9>AetherSDR<EOH>"
                                    "<APP_EQSL_QTH_NICKNAME:4>Home<CALL:5>K1ABC<MODE:3>FT8<QSO_DATE:8>20261210"
                                    "<TIME_ON:4>1523<RST_SENT:3>-05<BAND:3>20m<EOR>"),
              "...ADIFdata is eqsl.cpp:39-56's record, and a '&' or '+' in the password survives the query");
    }

    // A server that refuses.
    QStringList warnings;
    QObject::connect(&logger, &Ft8QsoLogger::warning, [&](const QString& w) { warnings << w; });
    eqsl.response = "Error: No match on eQSL_User/eQSL_Pswd";
    eqsl.requests.clear();
    logger.accept(q);
    check(waitFor([&] { return !warnings.isEmpty(); }) && warnings.first().contains(QLatin1String("No match")),
          "an eQSL refusal is reported");
    warnings.clear();
    cfg.eqsl = false;
    cfg.cloudlog = true;
    logger.setConfig(cfg);
    cloud.response = "{\"status\":\"failed\",\"reason\":\"wrong station id\"}";
    logger.accept(q);
    check(waitFor([&] { return !warnings.isEmpty(); }) && warnings.first().contains(QLatin1String("wrong station id")),
          "a Cloudlog 'failed' status is reported with its reason (Cloudlog.cpp:140-146)");

    // An unwritable log still goes on with the rest, and says so.
    Ft8QsoLogger bad;
    bad.setLogDir(underAFile(dir));
    int workedBad = 0;
    bad.setWorkedSink([&](const Ft8LogQso&) { ++workedBad; });
    QString error;
    check(!bad.accept(q, &error) && !error.isEmpty() && workedBad == 0,
          "an unwritable log file is an error and worked-before is not told");
}

// ---- the Test API Key button's request ------------------------------------------------------

void testApi()
{
    Ft8Fake::HttpServer server;
    Ft8Cloudlog cloudlog;
    QStringList verdicts;
    QObject::connect(&cloudlog, &Ft8Cloudlog::apiKeyOk, [&] { verdicts << "ok"; });
    QObject::connect(&cloudlog, &Ft8Cloudlog::apiKeyReadOnly, [&] { verdicts << "ro"; });
    QObject::connect(&cloudlog, &Ft8Cloudlog::apiKeyInvalid, [&] { verdicts << "invalid"; });
    server.contentType = "text/xml";
    server.response = "<auth><status>Valid</status><rights>rw</rights></auth>";
    cloudlog.testApi(server.url() + QStringLiteral("/index.php/api/qso/"), QStringLiteral("KEY1"));
    check(waitFor([&] { return verdicts.size() == 1; }) && verdicts.first() == QLatin1String("ok"), "a valid rw key is OK");
    check(server.requests.first().method == "GET" && server.requests.first().target == "/index.php/api/auth/KEY1",
          "Test API Key: GET {url}/index.php/api/auth/{key}, a trailing slash and the qso path removed (Cloudlog.cpp:101-122)");
    server.response = "<auth><status>Valid</status><rights>r</rights></auth>";
    cloudlog.testApi(server.url(), QStringLiteral("K"));
    waitFor([&] { return verdicts.size() == 2; });
    check(verdicts.value(1) == QLatin1String("ro"), "a valid key without rw is read-only");
    server.response = "<auth><status>Invalid</status></auth>";
    cloudlog.testApi(server.url(), QStringLiteral("K"));
    waitFor([&] { return verdicts.size() == 3; });
    check(verdicts.value(2) == QLatin1String("invalid"), "anything else is invalid");
}

// ---- secrets never reach the config -------------------------------------------------------

void secretsStayOutOfTheConfig()
{
    auto* store = new Ft8Fake::MemoryStore;
    store->values.insert(QString::fromLatin1(Ft8LogSecrets::kCloudlogKey), QStringLiteral("stored-key"));
    Ft8LogSecrets secrets{std::shared_ptr<IKiwiSdrCredentialStore>(store)};
    secrets.load();
    check(waitFor([&] { return secrets.isLoaded(); }) && secrets.cloudlogApiKey() == QLatin1String("stored-key")
              && secrets.eqslPassword().isEmpty(),
          "the secrets load from the store (a missing entry is empty)");
    secrets.setCloudlogApiKey(QStringLiteral("SEKRET-KEY-123"));
    secrets.setEqslPassword(QStringLiteral("pa$$w0rd-XYZ"));
    waitFor([&] { return store->values.value(QString::fromLatin1(Ft8LogSecrets::kEqslKey)) == QLatin1String("pa$$w0rd-XYZ"); });
    check(store->values.value(QString::fromLatin1(Ft8LogSecrets::kCloudlogKey)) == QLatin1String("SEKRET-KEY-123"),
          "set writes to the store");
    secrets.setEqslPassword(QString());
    waitFor([&] { return !store->values.contains(QString::fromLatin1(Ft8LogSecrets::kEqslKey)); });
    check(!store->values.contains(QString::fromLatin1(Ft8LogSecrets::kEqslKey)), "an empty value deletes the entry");
    secrets.setEqslPassword(QStringLiteral("pa$$w0rd-XYZ"));

    Ft8PocConfig c;
    c.logging.cloudlog = true;
    c.logging.cloudlogUrl = QStringLiteral("https://log.example.org");
    c.logging.cloudlogStationId = 3;
    c.logging.eqsl = true;
    c.logging.eqslUser = QStringLiteral("K5PTB");
    c.logging.eqslNick = QStringLiteral("Home");
    c.logging.remember.txPower = QStringLiteral("50");
    const QByteArray json = QJsonDocument(Ft8PocConfig::toDocument({}, c)).toJson(QJsonDocument::Compact);
    check(!json.contains("SEKRET-KEY-123") && !json.contains("pa$$w0rd-XYZ") && !json.contains("stored-key"),
          "neither secret is in the saved JSON");
    check(json.contains("log.example.org") && json.contains("K5PTB") && json.contains("Home"),
          "...while the URL, station id, user and QTH are (the grep is not vacuous)");
    check(Ft8PocConfig::fromDocument(Ft8PocConfig::toDocument({}, c)).logging == c.logging, "the logging section round-trips");
}

} // namespace

// Item 17: a QSO made with simulated decodes goes to the test log and nowhere else. Every group is on, and
// every destination is a localhost fake, so a leak would show as a request or a datagram.
void simulatedQso()
{
    QTemporaryDir dir;
    UdpPeer server, n1mm;
    Ft8Fake::HttpServer cloud, eqsl;
    Ft8Fake::MemoryStore* store = new Ft8Fake::MemoryStore;
    Ft8LogSecrets secrets{std::shared_ptr<IKiwiSdrCredentialStore>(store)};
    secrets.setCloudlogApiKey(QStringLiteral("cl-key-123"));
    secrets.setEqslPassword(QStringLiteral("pw"));
    Ft8UdpServer udp;
    Ft8PocConfig::Network nw;
    nw.udpServer = QStringLiteral("127.0.0.1");
    nw.udpPort = server.socket.localPort();
    udp.setConfig(nw);
    udp.start();
    waitFor([&] { return server.count(0) >= 1; });

    Ft8QsoLogger logger;
    logger.setLogDir(dir.path());
    logger.setUdp(&udp);
    logger.setSecrets(&secrets);
    logger.eqsl()->setEndpoint(QUrl(eqsl.url() + QStringLiteral("/qslcard/importADIF.cfm")));
    int worked = 0;
    logger.setWorkedSink([&](const Ft8LogQso&) { ++worked; });
    Ft8PocConfig::Logging cfg;
    cfg.n1mm = true;
    cfg.n1mmServer = QStringLiteral("127.0.0.1");
    cfg.n1mmPort = n1mm.socket.localPort();
    cfg.cloudlog = true;
    cfg.cloudlogUrl = cloud.url();
    cfg.eqsl = true;
    cfg.eqslUser = QStringLiteral("K5PTB");
    logger.setConfig(cfg);

    const Ft8LogQso q = sampleQso();
    check(logger.testLogPath() != logger.logPath() && logger.testLogPath().contains(QLatin1String("SIMULATED")),
          "the test log is a different file, and its name says it is simulated");
    check(logger.acceptSimulated(q), "acceptSimulated: the QSO is written");
    settle();
    QFile f(logger.testLogPath());
    f.open(QIODevice::ReadOnly);
    check(f.readAll().contains("<call:5>K1ABC"), "it is in the test log");
    check(!QFileInfo::exists(logger.logPath()), "the real log (wsjtx_log.adi) was not created");
    check(worked == 0, "worked-before did not learn it");
    check(server.count(5) == 0 && server.count(12) == 0, "no QSO Logged and no Logged ADIF went to the UDP server");
    check(n1mm.got.isEmpty(), "nothing went to the secondary UDP server");
    check(cloud.requests.isEmpty() && eqsl.requests.isEmpty(), "no Cloudlog or eQSL upload");

    // An activity's QSO made with simulated decodes never reaches the contest log either (item 17's rule, item 14).
    Ft8CabrilloLog cabrillo;
    cabrillo.setPath(Ft8CabrilloLog::filePath(dir.path()));
    logger.setCabrillo(&cabrillo);
    Ft8LogQso cq = q;
    cq.specOp = Ft8SpecOp::NaVhf;
    cq.xSent = QStringLiteral("EM13");
    cq.xRcvd = QStringLiteral("FN42");
    check(logger.acceptSimulated(cq), "acceptSimulated: an activity's QSO");
    check(cabrillo.count() == 0 && !QFileInfo::exists(Ft8CabrilloLog::filePath(dir.path())),
          "the contest log did not learn it, and no contest log file was made");

    // The control: the same QSO, real, reaches every one of them, so the checks above can fail.
    check(logger.accept(cq) && cabrillo.count() == 1, "the same activity QSO logged for real is in the contest log");
    // Its uploads land before the next QSO is logged: a new eQSL upload aborts one still running, as WSJT-X's
    // EQSL::upload does (Network/eqsl.cpp:40-43), and real QSOs are a slot apart, not microseconds.
    check(waitFor([&] { return cloud.requests.size() == 1 && eqsl.requests.size() == 1; }),
          "...and its Cloudlog and eQSL uploads arrive");
    {
        Ft8LogQso bad = cq;
        bad.xRcvd.clear();
        check(!logger.accept(bad) && logger.lastRefused() && cabrillo.count() == 1,
              "an activity's QSO the contest log refuses is not logged at all");
    }
    check(logger.accept(q), "the same QSO logged for real...");
    check(waitFor([&] { return server.count(5) == 2 && server.count(12) == 2 && !n1mm.got.isEmpty()
                               && cloud.requests.size() == 2 && eqsl.requests.size() == 2; }),
          "...reaches the UDP server, N1MM, Cloudlog and eQSL");
    check(QFileInfo::exists(logger.logPath()) && worked == 2, "...and the real log and worked-before");
}

// Not in WSJT-X (Paul, 2026-12-11): a QSO logged here is also appended to the app's ADIF log (the file chosen in
// SpotHub > Display), which the provider watches, so the highlights and spot colors are current without a
// re-export; the reload counts it once. Never for a simulated QSO, with the option off, twice into our own log,
// or into a file that is not there.
void appLog()
{
    QTemporaryDir dir;
    {
        QFile cty(dir.filePath(QStringLiteral("cty.dat")));
        cty.open(QIODevice::WriteOnly);
        cty.write("United States:           05:  08:  NA:   37.53:    91.67:     5.0:  K:\n    K,W,N;\n");
    }
    QString appPath = dir.filePath(QStringLiteral("export.adi"));
    // An export whose last record has no line end.
    const QByteArray original = "<adif_ver:5>3.1.0 <eoh>\n<call:4>W1AW <band:3>40m <mode:3>FT8 <qso_date:8>20261201 <eor>";
    {
        QFile f(appPath);
        f.open(QIODevice::WriteOnly);
        f.write(original);
    }
    const auto readAll = [](const QString& path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    };

    DxccColorProvider p;
    p.loadCtyDat(dir.filePath(QStringLiteral("cty.dat")));
    int imports = 0;
    QObject::connect(&p, &DxccColorProvider::importFinished, [&](int, int) { ++imports; });
    p.enableWorkedBefore();   // as the window does when it opens
    p.importAdifFile(appPath);
    p.setAutoReload(true, appPath);
    check(waitFor([&] { return imports >= 1; }) && p.qsoCount() == 1, "the app's ADIF log is imported: one QSO");

    Ft8QsoLogger logger;
    logger.setLogDir(dir.filePath(QStringLiteral("ft8")));
    logger.setAppLogSource([&] { return appPath; });
    logger.setWorkedSink([&](const Ft8LogQso& q) {   // as the window does
        QsoRecord rec;
        rec.callsign = q.call.toUpper();
        rec.band = q.band.toLower();
        rec.modeGroup = QStringLiteral("DATA");
        rec.gridsquare = q.grid.left(4).toUpper();
        rec.qsoDate = q.on.date();
        p.addQso(rec);
    });
    QStringList warnings;
    QObject::connect(&logger, &Ft8QsoLogger::warning, [&](const QString& w) { warnings << w; });
    Ft8PocConfig::Logging cfg;
    logger.setConfig(cfg);

    const Ft8LogQso q = sampleQso();
    check(logger.accept(q), "accept: logged");
    const QByteArray after = readAll(appPath);
    const QVector<QsoRecord> records = AdifParser::parseFile(appPath);
    check(after.startsWith(original) && records.size() == 2 && records.last().callsign == QLatin1String("K1ABC")
              && records.last().band == QLatin1String("20m") && records.last().modeGroup == QLatin1String("DATA"),
          "the QSO is appended to the app's ADIF log, after the untouched export, as a record the importer reads");
    check(readAll(logger.logPath()).contains("<call:5>K1ABC"), "...and it is in our own log too");
    check(p.qsoCount() == 2 && p.workedBefore().callWorked(QStringLiteral("K1ABC"), QStringLiteral("20m"), QStringLiteral("DATA")),
          "the highlights know it at once");
    const int before = imports;
    check(waitFor([&] { return imports > before; }, 8000), "the provider reloads the changed file by itself");
    check(p.qsoCount() == 2 && p.workedBefore().callWorked(QStringLiteral("K1ABC"), QStringLiteral("20m"), QStringLiteral("DATA")),
          "...and counts the QSO once");

    Ft8LogQso sim = q;
    sim.call = QStringLiteral("K2SIM");
    check(logger.acceptSimulated(sim) && readAll(appPath) == after, "a simulated QSO is not added to the app's log");

    cfg.addToAppLog = false;
    logger.setConfig(cfg);
    Ft8LogQso off = q;
    off.call = QStringLiteral("K3OFF");
    check(logger.accept(off) && readAll(appPath) == after, "with the option off, the app's log is left alone");

    cfg.addToAppLog = true;
    logger.setConfig(cfg);
    appPath = logger.logPath();
    const int own = AdifParser::parseFile(appPath).size();
    Ft8LogQso same = q;
    same.call = QStringLiteral("K4OWN");
    check(logger.accept(same) && AdifParser::parseFile(appPath).size() == own + 1,
          "when the app's log is our own log, the QSO is written to it once");

    appPath = dir.filePath(QStringLiteral("gone.adi"));
    warnings.clear();
    check(logger.accept(q) && !QFileInfo::exists(appPath) && warnings.size() == 1 && warnings.first().contains(QLatin1String("gone.adi")),
          "a chosen log that is not there is not created; a warning says so");
    appPath.clear();
    warnings.clear();
    check(logger.accept(q) && warnings.isEmpty(), "no log chosen: nothing more, no warning");
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    adif();
    decision();
    dialogDefaults();
    logFile();
    loggerSteps();
    simulatedQso();
    appLog();
    testApi();
    secretsStayOutOfTheConfig();
    return g_failures ? 1 : 0;
}
