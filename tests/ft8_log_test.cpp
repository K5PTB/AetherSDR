// FT8/FT4 logging: the ADIF record against WSJT-X's QSOToADIF (logbook.cpp:77-181, worked out by hand below), when the
// Log QSO window opens and what it starts with, the log file, and where a logged QSO goes. Every socket is on 127.0.0.1.

#include "core/AdifParser.h"
#include "core/DxccColorProvider.h"
#include "models/Ft8CabrilloLog.h"
#include "models/Ft8Log.h"
#include "models/Ft8ToolConfig.h"
#include "models/Ft8QsoLogger.h"
#include "models/Ft8QsoSequencer.h"
#include "models/Ft8UdpServer.h"

#include <QCoreApplication>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QNetworkDatagram>
#include <QTemporaryDir>
#include <QUdpSocket>
#include <QTimeZone>
#include <QThread>

#include <algorithm>
#include <cstdio>
#include <functional>

using namespace AetherSDR;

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
    q.freqHz = 14075500;   // the dial 14.074 plus the Tx offset 1500, as WSJT-X logs it
    q.myCall = QStringLiteral("W5XYZ");
    q.myGrid = QStringLiteral("EM13");
    return q;
}

// ---- the record -------------------------------------------------------------------------

void adif()
{
    Ft8LogQso q = sampleQso();
    // logbook.cpp:86-113 in order; "<freq:9>14.075500" is dial/1e6 to six places; no tx_pwr, comment, name,
    // operator, prop_mode, sat_* or freq_rx while those are empty (:106-146).
    check(Ft8Log::qsoToAdif(q)
              == "<call:5>K1ABC <gridsquare:4>FN42 <mode:3>FT8 <rst_sent:3>-05 <rst_rcvd:3>-10 <qso_date:8>20261210 "
                 "<time_on:6>152345 <qso_date_off:8>20261210 <time_off:6>152430 <band:3>20m <freq:9>14.075500 "
                 "<station_callsign:5>W5XYZ <my_gridsquare:4>EM13",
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
                 "<station_callsign:5>W5XYZ <my_gridsquare:4>EM13 <tx_pwr:2>50 <comment:25>FT8  Sent: -05  Rcvd: -10 "
                 "<name:3>Bob <operator:5>K5ABC <prop_mode:3>SAT <sat_name:5>AO-91 <sat_mode:1>B <freq_rx:7>14.0741",
          "ADIF: the optional fields follow in the order tx_pwr, comment, name, operator, prop_mode, sat_name, sat_mode, freq_rx");

    q = sampleQso();
    q.grid.clear();
    q.myGrid.clear();
    check(Ft8Log::qsoToAdif(q).contains("<gridsquare:0> <mode") && !Ft8Log::qsoToAdif(q).contains("my_gridsquare"),
          "ADIF: an empty gridsquare is still written (:87), an empty my_gridsquare is not (:109)");

    check(Ft8Log::loggedAdifText("<call:1>X")
              == QByteArray("\n<adif_ver:5>3.1.0\n<programid:9>AetherSDR\n<EOH>\n<call:1>X <EOR>"),
          "Logged ADIF text: MessageClient.cpp:675 with our program id");
}

// logbook.cpp:119-181: what a contest adds to the record.
void contestAdif()
{
    struct Case { Ft8SpecOp op; const char* sent; const char* rcvd; const char* tail; const char* name; };
    const Case cases[] = {
        {Ft8SpecOp::NaVhf, "EM13", "FN42", "", "a grid exchange adds nothing"},
        {Ft8SpecOp::Rtty, "549 0017", "579 WI", " <stx:4>0017 <state:2>WI", "FT Roundup: my number, their state"},
        {Ft8SpecOp::Rtty, "549 NJ", "579 0123", " <srx:4>0123", "...their number"},
        {Ft8SpecOp::EuVhf, "540001 EM13KL", "570012 JO65AB", " <stx:4>0001 <srx:4>0012", "EU VHF: the numbers after the reports"},
        {Ft8SpecOp::FieldDay, "6A SNJ", "3A WI", " <contest_id:14>ARRL-FIELD-DAY <SRX_STRING:5>3A WI <class:2>3A <arrl_sect:2>WI", "Field Day: class and section"},
    };
    for (const Case& c : cases) {
        Ft8LogQso q = sampleQso();
        const QByteArray plain = Ft8Log::qsoToAdif(q);
        q.contest = c.op;
        q.xSent = QLatin1String(c.sent);
        q.xRcvd = QLatin1String(c.rcvd);
        check(Ft8Log::qsoToAdif(q) == plain + c.tail, c.name);
    }
}

void decision()
{
    Ft8ToolConfig::Logging l;
    check(l.promptToLog == false && l.autoLog && l.contestingOnly,
          "the stored defaults are PromptToLog off, AutoLog on, ContestingOnly on (Configuration.cpp:2608-2610)");
    check(Ft8Log::decide(l, Ft8SpecOp::None) == Ft8Log::Action::Prompt,
          "defaults: a completed QSO opens the dialog (AutoLog is on, but ContestingOnly blocks the silent log, logqso.cpp:353)");
    check(Ft8Log::decide(l, Ft8SpecOp::FieldDay) == Ft8Log::Action::Auto, "...in a contest it is logged at once");
    l.contestingOnly = false;
    check(Ft8Log::decide(l, Ft8SpecOp::None) == Ft8Log::Action::Auto, "AutoLog on and Contesting only off: logged without the dialog");
    l.promptToLog = true;
    check(Ft8Log::decide(l, Ft8SpecOp::None) == Ft8Log::Action::Auto, "...Prompt on as well: AutoLog still wins, as in initLogQSO");
    l.autoLog = false;
    check(Ft8Log::decide(l, Ft8SpecOp::None) == Ft8Log::Action::Prompt, "Prompt only: the dialog");
    l.promptToLog = false;
    check(Ft8Log::decide(l, Ft8SpecOp::None) == Ft8Log::Action::None, "neither: nothing is logged (mainwindow.cpp:8113 never starts the timer)");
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
    Ft8ToolConfig::Logging l;
    auto make = [&] { return Ft8Log::initialQso(c, QStringLiteral("FT8"), 14075500, QStringLiteral("20m"),
                                                 QStringLiteral("W5XYZ"), QStringLiteral("EM13"), l, {}); };
    Ft8LogQso q = make();
    check(q.grid == QLatin1String("FN42AB") && q.comments.isEmpty() && q.mode == QLatin1String("FT8")
              && q.operatorCall.isEmpty() && q.band == QLatin1String("20m") && q.freqHz == 14075500,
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

    Ft8ToolConfig::Logging::Remember r;
    r.saveComments = false;
    q.comments = QStringLiteral("x");
    q.txPower = QStringLiteral("100");
    Ft8Log::remember(r, q);
    check(r.txPower == QLatin1String("100") && r.comments.isEmpty(),
          "storeSettings: the Tx power is kept always, the comment only when Retain is on (:155-160)");
}

// ---- the file -------------------------------------------------------------------------

bool waitFor(const std::function<bool()>& done, int ms = 5000)
{
    QElapsedTimer clock;
    clock.start();
    while (!done() && clock.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
    return done();
}

QByteArray readAll(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly | QIODevice::Text) ? f.readAll() : QByteArray();
}

void writeAll(const QString& path, const QByteArray& body)
{
    QFile f(path);
    check(f.open(QIODevice::WriteOnly) && f.write(body) == body.size(), "(a test file is written)");
}

void logFile()
{
    QTemporaryDir dir;
    const QString path = Ft8Log::logFilePath(dir.filePath(QStringLiteral("ft8")));
    check(path.endsWith(QLatin1String("/ft8/wsjtx_log.adi")), "the log is wsjtx_log.adi in the folder it is given");
    QString err;
    const QDateTime now = utc(2026, 12, 10, 15, 30, 0);
    check(Ft8Log::appendToLog(path, "<call:1>A", now, QStringLiteral("1.2"), &err)
              && Ft8Log::appendToLog(path, "<call:1>B", now, QStringLiteral("1.2"), &err),
          "append creates the folder and the file, and appends");
    check(readAll(path) == "ADIF Export\n<adif_ver:5>3.1.1\n<created_timestamp:15>20261210 153000\n<programid:9>AetherSDR\n"
                           "<programversion:3>1.2\n<eoh>\n<call:1>A <eor>\n<call:1>B <eor>\n",
          "one header (WorkedBefore.cpp:457-467), then each record and ' <eor>' (:476)");
    const QString other = dir.filePath(QStringLiteral("other.adi"));
    writeAll(other, "<eoh>\n<call:1>A <eor>");
    check(Ft8Log::appendToLog(other, "<call:1>B", now, QStringLiteral("1.2"), &err)
              && readAll(other) == "<eoh>\n<call:1>A <eor>\n<call:1>B <eor>\n",
          "a file whose last record has no line end gets the new one on a line of its own");
    QString bad;
    check(!Ft8Log::appendToLog(underAFile(dir) + QStringLiteral("/wsjtx_log.adi"), "x", now, QStringLiteral("1"), &bad)
              && !bad.isEmpty(),
          "an unwritable path is reported with its reason");
}

// ---- where a logged QSO goes ---------------------------------------------------------------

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

void loggedQso()
{
    QTemporaryDir dir;
    UdpPeer server, n1mm;
    Ft8UdpServer udp;
    Ft8ToolConfig::Network nw;
    nw.udpServer = QStringLiteral("127.0.0.1");
    nw.udpPort = server.socket.localPort();
    udp.setConfig(nw);
    udp.start();

    Ft8QsoLogger logger;
    logger.setLogDir(dir.path());
    logger.setUdp(&udp);
    Ft8ToolConfig::Logging cfg;
    cfg.n1mmPort = n1mm.socket.localPort();
    logger.setConfig(cfg);
    int worked = 0;
    logger.setWorkedSink([&](const Ft8LogQso&) { ++worked; });
    QList<QByteArray> records;
    QObject::connect(&logger, &Ft8QsoLogger::logged, [&](const Ft8LogQso&, const QByteArray& adif) { records << adif; });
    const Ft8LogQso q = sampleQso();
    QString error;
    check(logger.log(q, &error) && readAll(logger.logPath()).contains("<call:5>K1ABC") && worked == 1
              && records == QList<QByteArray>{Ft8Log::qsoToAdif(q)},
          "a logged QSO is in the file, worked-before learns it, and the uploads are told");
    check(waitFor([&] { return server.count(5) == 1 && server.count(12) == 1; }), "QSO Logged and Logged ADIF go to the UDP server");
    waitFor([] { return false; }, 100);
    check(n1mm.got.isEmpty(), "the secondary UDP server is off by default");

    cfg.n1mm = true;
    logger.setConfig(cfg);
    logger.log(q, &error);
    check(waitFor([&] { return !n1mm.got.isEmpty(); }) && n1mm.got.first() == Ft8Log::qsoToAdif(q) + " <eor>",
          "...and gets the ADIF and ' <eor>' in one datagram when on (mainwindow.cpp:10635)");

    // Nothing goes anywhere unless the QSO is in the file.
    const int at = worked;
    waitFor([&] { return server.count(5) == 2; });
    logger.setLogDir(underAFile(dir));
    check(!logger.log(q, &error) && error.contains(QLatin1String("Not logged")), "a log that cannot be written says so");
    Ft8LogQso nameless = q;
    nameless.call = QStringLiteral(" ");
    logger.setLogDir(dir.path());
    const QByteArray before = readAll(logger.logPath());
    check(!logger.log(nameless, &error) && readAll(logger.logPath()) == before, "a QSO without a call is not logged");
    waitFor([] { return false; }, 200);
    check(worked == at && records.size() == 2 && server.count(5) == 2 && n1mm.got.size() == 1, "...and neither is sent or remembered");
}

// Ours: the app's ADIF log (SpotHub > Display) gets the QSO too.
// A contest QSO is in the contest log and the ADIF log, or in neither.
void contestQso()
{
    QTemporaryDir dir;
    Ft8CabrilloLog contest;
    contest.setPath(Ft8CabrilloLog::filePath(dir.path()));
    Ft8QsoLogger logger;
    logger.setLogDir(dir.path());
    logger.setContestLog(&contest);
    UdpPeer server;
    Ft8UdpServer udp;
    Ft8ToolConfig::Network nw;
    nw.udpServer = QStringLiteral("127.0.0.1");
    nw.udpPort = server.socket.localPort();
    udp.setConfig(nw);
    udp.start();
    logger.setUdp(&udp);
    QByteArray record;
    QObject::connect(&logger, &Ft8QsoLogger::logged, [&record](const Ft8LogQso&, const QByteArray& adif) { record = adif; });
    Ft8LogQso q = sampleQso();
    QString error;
    check(logger.log(q, &error) && contest.qsos().isEmpty(), "outside a contest the contest log stays empty");
    q.contest = Ft8SpecOp::Rtty;
    q.xSent = QStringLiteral("549 nj");
    q.rptSent.clear();
    record.clear();
    check(!logger.log(q, &error) && error.contains(QLatin1String("exchange")) && record.isEmpty() && contest.qsos().isEmpty(),
          "a contest QSO without the exchange received is not logged, and says why");
    q.xRcvd = QStringLiteral("579 wi ");
    check(logger.log(q, &error) && contest.qsos().size() == 1
              && contest.qsos().first() == Ft8CabrilloQso{14075500, QStringLiteral("FT8"), q.off.toSecsSinceEpoch(), QStringLiteral("K1ABC"),
                                                          QStringLiteral("549 NJ"), QStringLiteral("579 WI")},
          "with both it is in the contest log");
    check(record.contains("<rst_sent:3>549") && record.contains("<rst_rcvd:3>579") && record.contains("<state:2>WI"),
          "...and in the ADIF log, with the exchange's reports");
    check(waitFor([&] {
              QByteArray both;   // as the datagram has them, one after the other
              QDataStream ds(&both, QIODevice::WriteOnly);
              ds << QByteArray("549 NJ") << QByteArray("579 WI");
              return std::any_of(server.got.cbegin(), server.got.cend(), [&both](const QByteArray& d) { return d.contains(both); });
          }), "...and QSO Logged has both");
    q.contest = Ft8SpecOp::NaVhf;
    q.xSent = QStringLiteral("EM13");
    q.xRcvd = QStringLiteral("EN37");
    check(logger.log(q, &error) && record.contains("<gridsquare:4>EN37"), "in a grid contest the grid is the exchange's");

    check(QFile::remove(logger.logPath()) && QDir().mkdir(logger.logPath()), "(the ADIF log can't be written)");
    check(!logger.log(q, &error) && error.contains(logger.logPath()) && contest.qsos().size() == 2, "then the contest log doesn't keep it either");
    contest.setPath(contest.path());
    check(contest.qsos().size() == 2, "...nor its file");
}

void appLog()
{
    QTemporaryDir dir;
    QString appPath = dir.filePath(QStringLiteral("export.adi"));
    const QByteArray original = "<adif_ver:5>3.1.0 <eoh>\n<call:4>W1AW <band:3>40m <mode:3>FT8 <qso_date:8>20261201 <eor>";
    writeAll(appPath, original);
    Ft8QsoLogger logger;
    logger.setLogDir(dir.filePath(QStringLiteral("ft8")));
    logger.setAppLogSource([&] { return appPath; });
    QStringList warnings;
    QObject::connect(&logger, &Ft8QsoLogger::warning, [&](const QString& w) { warnings << w; });
    Ft8LogQso q = sampleQso();
    q.mode = QStringLiteral("FT4");
    QString error;
    check(logger.log(q, &error), "(logged)");
    const QVector<QsoRecord> records = AdifParser::parseFile(appPath);
    check(readAll(appPath).startsWith(original) && records.size() == 2 && records.last().callsign == QLatin1String("K1ABC")
              && records.last().band == QLatin1String("20m") && records.last().mode == QLatin1String("FT4")
              && records.last().gridsquare == QLatin1String("FN42"),
          "the QSO is appended to the app's ADIF log, as a record the importer reads");
    Ft8ToolConfig::Logging cfg;
    cfg.addToAppLog = false;
    logger.setConfig(cfg);
    const QByteArray after = readAll(appPath);
    check(logger.log(q, &error) && readAll(appPath) == after, "with the option off, that log is left alone");

    logger.setConfig({});
    appPath = logger.logPath();
    const qsizetype own = AdifParser::parseFile(appPath).size();
    check(logger.log(q, &error) && AdifParser::parseFile(appPath).size() == own + 1, "when it is the tool's own log, the QSO is there once");
    appPath = dir.filePath(QStringLiteral("gone.adi"));
    warnings.clear();
    check(logger.log(q, &error) && !QFileInfo::exists(appPath) && warnings.size() == 1, "one that is not there is not created: a warning says so");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    adif();
    contestAdif();
    decision();
    dialogDefaults();
    logFile();
    loggedQso();
    contestQso();
    appLog();
    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
