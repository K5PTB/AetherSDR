// FT8 PoC: UDP interoperability driver (E2E-TEST-PLAN 6). Our Ft8UdpServer, pointed at 127.0.0.1:<port>, sends one of
// each message with distinctive values and prints, as JSON lines, what it sent ("sent") and every request it received
// ("got"), for comparison with what WSJT-X's own MessageServer decoded (udp_oracle). Loopback only.
// Usage: ft8_udp_driver <port> <seconds>
#include "models/Ft8Jt9PocModel.h"
#include "models/Ft8PocConfig.h"
#include "models/Ft8UdpMessages.h"
#include "models/Ft8UdpServer.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#include <cstdio>

using namespace AetherSDR;

static void out(const QJsonObject& o)
{
    std::printf("%s\n", QJsonDocument(o).toJson(QJsonDocument::Compact).constData());
    std::fflush(stdout);
}

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    const int port = QString(argv[1]).toInt();
    const int seconds = QString(argv[2]).toInt();
    Ft8UdpServer udp;
    Ft8PocConfig::Network net;
    net.udpServer = QStringLiteral("127.0.0.1");
    net.udpPort = port;
    net.acceptRequests = true;
    udp.setConfig(net);
    udp.setVersion(QStringLiteral("9.8.7"), QStringLiteral("abc123"));

    QObject::connect(&udp, &Ft8UdpServer::replyRequested, [](const Ft8Udp::Request& r) {
        out({{"got", "reply"}, {"timeMs", double(r.replyTimeMs)}, {"snr", r.replySnr}, {"dt", QString::number(r.replyDeltaTime, 'f', 2)},
             {"df", double(r.replyDeltaFreq)}, {"mode", r.replyMode}, {"message", r.replyMessage},
             {"lowConfidence", r.replyLowConfidence}, {"modifiers", int(r.replyModifiers)}});
    });
    QObject::connect(&udp, &Ft8UdpServer::haltTxRequested, [](bool autoOnly) { out({{"got", "halt_tx"}, {"autoOnly", autoOnly}}); });
    QObject::connect(&udp, &Ft8UdpServer::freeTextRequested, [](const QString& t, bool send) { out({{"got", "free_text"}, {"text", t}, {"send", send}}); });
    QObject::connect(&udp, &Ft8UdpServer::locationRequested, [](const QString& g) { out({{"got", "location"}, {"grid", g}}); });
    QObject::connect(&udp, &Ft8UdpServer::clearRequested, [](int w) { out({{"got", "clear"}, {"window", w}}); });
    QObject::connect(&udp, &Ft8UdpServer::configureRequested, [](const Ft8Udp::Request& r) {
        out({{"got", "configure"}, {"mode", r.cfgMode}, {"frequencyTolerance", double(r.cfgFrequencyTolerance)}, {"submode", r.cfgSubmode},
             {"trPeriod", double(r.cfgTrPeriod)}, {"rxDf", double(r.cfgRxDf)}, {"dxCall", r.cfgDxCall}, {"dxGrid", r.cfgDxGrid},
             {"generate", r.cfgGenerateMessages}});
    });
    QObject::connect(&udp, &Ft8UdpServer::requestAccepted, [](int type) { out({{"got", "accepted"}, {"type", type}}); });
    QObject::connect(&udp, &Ft8UdpServer::requestRefused, [](int type, const QString& why) { out({{"got", "refused"}, {"type", type}, {"why", why}}); });
    QObject::connect(&udp, &Ft8UdpServer::error, [](const QString& e) { out({{"got", "error"}, {"text", e}}); });

    if (!udp.start()) { out({{"error", "start failed"}}); return 2; }
    out({{"sent", "heartbeat"}, {"id", "AetherSDR"}, {"version", "9.8.7"}, {"revision", "abc123"}});

    QTimer::singleShot(500, [&] {
        Ft8Udp::StatusFields s;
        s.dialHz = 14074000; s.mode = QStringLiteral("FT8"); s.dxCall = QStringLiteral("W1AW"); s.report = QStringLiteral("-07");
        s.txMode = QStringLiteral("FT8"); s.txEnabled = true; s.transmitting = false; s.decoding = true; s.rxDf = 1511; s.txDf = 1623;
        s.deCall = QStringLiteral("K5PTB"); s.deGrid = QStringLiteral("EM10"); s.dxGrid = QStringLiteral("FN31"); s.txWatchdog = false;
        s.subMode = QString(); s.fastMode = false; s.specialOp = 0; s.frequencyTolerance = 20; s.trPeriod = 15;
        s.configurationName = QStringLiteral("Default"); s.txMessage = QStringLiteral("W1AW K5PTB EM10");
        udp.setStatus(s);
        out({{"sent", "status"}, {"dialHz", double(s.dialHz)}, {"mode", s.mode}, {"dxCall", s.dxCall}, {"report", s.report}, {"txMode", s.txMode},
             {"txEnabled", s.txEnabled}, {"transmitting", s.transmitting}, {"decoding", s.decoding}, {"rxDf", double(s.rxDf)}, {"txDf", double(s.txDf)},
             {"deCall", s.deCall}, {"deGrid", s.deGrid}, {"dxGrid", s.dxGrid}, {"txWatchdog", s.txWatchdog}, {"subMode", s.subMode},
             {"fastMode", s.fastMode}, {"specialOp", int(s.specialOp)}, {"frequencyTolerance", double(s.frequencyTolerance)},
             {"trPeriod", double(s.trPeriod)}, {"configurationName", s.configurationName}, {"txMessage", s.txMessage}});

        Ft8PocDecode live;
        live.mode = QStringLiteral("FT8"); live.slotUtc = 123445; live.snr = -11; live.dt = 0.3; live.hz = 1234;
        live.message = QStringLiteral("CQ W1AW FN31");
        udp.postDecode(live);
        out({{"sent", "decode"}, {"isNew", true}, {"time", "12:34:45.000"}, {"snr", -11}, {"dt", "0.30"}, {"df", 1234.0}, {"mode", "~"},
             {"message", "CQ W1AW FN31"}, {"lowConfidence", false}, {"offAir", false}});
        Ft8PocDecode ft4 = live;
        ft4.mode = QStringLiteral("FT4"); ft4.slotUtc = 123452; ft4.snr = 3; ft4.dt = -0.2; ft4.hz = 2211;
        ft4.message = QStringLiteral("K1ABC W9XYZ R-05");
        udp.postDecode(ft4);
        out({{"sent", "decode"}, {"isNew", true}, {"time", "12:34:52.000"}, {"snr", 3}, {"dt", "-0.20"}, {"df", 2211.0}, {"mode", "+"},
             {"message", "K1ABC W9XYZ R-05"}, {"lowConfidence", false}, {"offAir", false}});
        Ft8PocDecode replayed = live;
        replayed.replayed = true; replayed.slotUtc = 101500; replayed.message = QStringLiteral("CQ DX JA1XYZ PM95"); replayed.hz = 800;
        udp.postDecode(replayed);
        out({{"sent", "decode"}, {"isNew", false}, {"time", "10:15:00.000"}, {"snr", -11}, {"dt", "0.30"}, {"df", 800.0}, {"mode", "~"},
             {"message", "CQ DX JA1XYZ PM95"}, {"lowConfidence", false}, {"offAir", true}});

        udp.postClear();
        out({{"sent", "clear"}});

        Ft8Udp::QsoLoggedFields q;
        q.timeOn = QDateTime(QDate(2026, 12, 11), QTime(12, 30, 15), QTimeZone::UTC);
        q.timeOff = QDateTime(QDate(2026, 12, 11), QTime(12, 33, 0), QTimeZone::UTC);
        q.dxCall = QStringLiteral("W1AW"); q.dxGrid = QStringLiteral("FN31"); q.txFrequencyHz = 14075623; q.mode = QStringLiteral("FT8");
        q.reportSent = QStringLiteral("-07"); q.reportReceived = QStringLiteral("-12"); q.txPower = QStringLiteral("2");
        q.comments = QStringLiteral("e2e test"); q.name = QStringLiteral("Hiram"); q.operatorCall = QString(); q.myCall = QStringLiteral("K5PTB");
        q.myGrid = QStringLiteral("EM10"); q.exchangeSent = QString(); q.exchangeReceived = QString(); q.propMode = QString();
        const QByteArray adif = "<call:4>W1AW <gridsquare:4>FN31 <mode:3>FT8 <rst_sent:3>-07 <rst_rcvd:3>-12 <qso_date:8>20261211 "
                                "<time_on:6>123015 <qso_date_off:8>20261211 <time_off:6>123300 <band:3>20m <freq:9>14.075623 "
                                "<station_callsign:5>K5PTB <my_gridsquare:4>EM10 <tx_pwr:1>2 <comment:8>e2e test <name:5>Hiram <eor>";
        udp.postQsoLogged(q, adif);
        out({{"sent", "qso_logged"}, {"timeOff", "2026-12-11T12:33:00.000Z"}, {"dxCall", "W1AW"}, {"dxGrid", "FN31"}, {"txFrequencyHz", 14075623.0},
             {"mode", "FT8"}, {"reportSent", "-07"}, {"reportReceived", "-12"}, {"txPower", "2"}, {"comments", "e2e test"}, {"name", "Hiram"},
             {"timeOn", "2026-12-11T12:30:15.000Z"}, {"operatorCall", ""}, {"myCall", "K5PTB"}, {"myGrid", "EM10"}, {"exchangeSent", ""},
             {"exchangeReceived", ""}, {"propMode", ""}, {"satellite", ""}, {"satMode", ""}, {"freqRx", ""}});
        out({{"sent", "logged_adif"}, {"adif", QString::fromLatin1(adif)}});
    });
    QTimer::singleShot(seconds * 1000, [&] { udp.stop(); out({{"sent", "close"}}); QTimer::singleShot(300, &app, &QCoreApplication::quit); });
    return app.exec();
}
