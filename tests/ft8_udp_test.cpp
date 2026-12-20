// FT8 PoC WSJT-X UDP server: each outgoing message against the layout in
// ~/wsjtx/Network/NetworkMessage.hpp (written byte by byte here, not with the encoder under test),
// the requests it reads and the ones it refuses, AetherSDR's own WsjtxClient reading our output,
// and a Replay. Sockets are on 127.0.0.1 only: nothing here is sent to a multicast group or to
// any other host.

#include "core/WsjtxClient.h"
#include "models/Ft8Jt9PocModel.h"
#include "models/Ft8Log.h"
#include "models/Ft8UdpMessages.h"
#include "models/Ft8UdpServer.h"

#include <QCoreApplication>
#include <QDataStream>
#include <QElapsedTimer>
#include <QNetworkDatagram>
#include <QStandardPaths>
#include <QThread>
#include <QTimeZone>
#include <QNetworkInterface>
#include <QUdpSocket>

#include <cstdio>
#include <cstring>
#include <functional>

using namespace AetherSDR;

namespace {

int g_failures = 0;

void check(bool ok, const char* name)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", name);
    g_failures += !ok;
}

bool waitFor(const std::function<bool()>& done, int ms = 2000)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
    return done();
}

// Pump events for a while: used to show that something does NOT arrive.
void settle(int ms = 150)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
}

// ---- NetworkMessage.hpp, by hand -------------------------------------------------------

// Appends big-endian fields to a byte array directly (no QDataStream), so the expected bytes
// do not share any code with the encoder under test.
struct Raw {
    QByteArray bytes;
    Raw(quint32 schema, quint32 type, const char* id)
    {
        u32(0xadbccbda); u32(schema); u32(type); str(id);
    }
    Raw& u8(quint8 v) { bytes.append(char(v)); return *this; }
    Raw& u16(quint16 v) { return u8(v >> 8).u8(v & 0xff); }
    Raw& u32(quint32 v) { return u16(v >> 16).u16(v & 0xffff); }
    Raw& i32(qint32 v) { return u32(quint32(v)); }
    Raw& u64(quint64 v) { return u32(quint32(v >> 32)).u32(quint32(v & 0xffffffffu)); }
    Raw& b(bool v) { return u8(v ? 1 : 0); }
    Raw& f64(double v)
    {
        quint64 bits;
        std::memcpy(&bits, &v, 8);
        return u64(bits);
    }
    Raw& str(const char* s)   // quint32 length, then the UTF-8 bytes
    {
        const QByteArray a(s);
        u32(quint32(a.size()));
        bytes.append(a);
        return *this;
    }
    Raw& color(int r, int g, int bl)   // QColor in the Qt 5.4 stream: spec Rgb, alpha, r, g, b, pad
    {
        return u8(1).u16(0xffff).u16(quint16(r * 257)).u16(quint16(g * 257)).u16(quint16(bl * 257)).u16(0);
    }
    Raw& invalidColor() { return u8(0).u16(0).u16(0).u16(0).u16(0).u16(0); }
};

QByteArray request(quint32 type, const char* id, const std::function<void(Raw&)>& fill = {})
{
    Raw r(3, type, id);
    if (fill) fill(r);
    return r.bytes;
}

// ---- a "server": a localhost socket the server under test sends to -------------------------

struct Peer {
    QUdpSocket socket;
    QList<QByteArray> received;
    QHostAddress lastAddr;
    quint16 lastPort = 0;
    explicit Peer(const QHostAddress& at = QHostAddress(QHostAddress::LocalHost))
    {
        socket.bind(at, 0);
        QObject::connect(&socket, &QUdpSocket::readyRead, [this] {
            while (socket.hasPendingDatagrams()) {
                const QNetworkDatagram d = socket.receiveDatagram();
                received.append(d.data());
                lastAddr = d.senderAddress();
                lastPort = quint16(d.senderPort());
            }
        });
    }
    quint16 port() const { return socket.localPort(); }
    void send(const QByteArray& data) { socket.writeDatagram(data, lastAddr, lastPort); }
    // How many received datagrams have this message type.
    int count(quint32 type) const
    {
        int n = 0;
        for (const QByteArray& d : received) n += typeOf(d) == type;
        return n;
    }
    static quint32 typeOf(const QByteArray& d)
    {
        QDataStream ds(d);
        quint32 m, s, t = 999;
        ds >> m >> s >> t;
        return t;
    }
    QByteArray last(quint32 type) const
    {
        for (int i = received.size() - 1; i >= 0; --i)
            if (typeOf(received[i]) == type) return received[i];
        return {};
    }
};

Ft8PocConfig::Network configFor(const Peer& p, bool accept)
{
    Ft8PocConfig::Network n;
    n.udpServer = QStringLiteral("127.0.0.1");
    n.udpPort = p.port();
    n.acceptRequests = accept;
    return n;
}

Ft8PocDecode sampleDecode()
{
    Ft8PocDecode d;
    d.slotUtc = 152515;
    d.snr = -7;
    d.dt = 0.3;
    d.hz = 1172;
    d.message = QStringLiteral("CQ DX K1ABC FN42");
    d.raw = QStringLiteral("152515  -7  0.3 1172 ~  CQ DX K1ABC FN42");
    return d;
}

// ---- the layouts -------------------------------------------------------------------------

void messageLayouts()
{
    check(Ft8Udp::heartbeat(QStringLiteral("AetherSDR-FT8"), 2, QStringLiteral("1.2.3"), QStringLiteral("FT8 PoC"))
              == Raw(2, 0, "AetherSDR-FT8").u32(3).str("1.2.3").str("FT8 PoC").bytes,
          "Heartbeat: id, maximum schema 3, version, revision (schema 2 in the header until negotiated)");

    Ft8Udp::StatusFields s;
    s.dialHz = 14074000;
    s.deCall = QStringLiteral("K5PTB");
    s.deGrid = QStringLiteral("EM13");
    s.decoding = true;
    s.rxDf = 1500;
    s.txDf = 1234;
    const QByteArray expected = Raw(3, 1, "AetherSDR-FT8")
        .u64(14074000).str("FT8").str("").str("").str("FT8")   // dial, mode, DX call, report, Tx mode
        .b(false).b(false).b(true)                               // Tx enabled, transmitting, decoding
        .u32(1500).u32(1234).str("K5PTB").str("EM13").str("")    // Rx DF, Tx DF, DE call, DE grid, DX grid
        .b(false).str("").b(false).u8(0)                         // Tx watchdog, sub-mode, fast mode, special op
        .u32(0xffffffff).u32(0xffffffff).str("Default").str("")  // tolerance, T/R period, configuration, Tx message
        .bytes;
    check(Ft8Udp::status(QStringLiteral("AetherSDR-FT8"), 3, s) == expected, "Status: every field in NetworkMessage.hpp's order");

    Ft8Udp::DecodeFields d;
    d.timeMs = ((15 * 60 + 25) * 60 + 15) * 1000;
    d.snr = -7;
    d.deltaTime = 0.25;
    d.deltaFreq = 1172;
    d.message = QStringLiteral("CQ DX K1ABC FN42");
    check(Ft8Udp::decode(QStringLiteral("AetherSDR-FT8"), 3, d)
              == Raw(3, 2, "AetherSDR-FT8").b(true).u32(55515000).i32(-7).f64(0.25).u32(1172).str("~")
                     .str("CQ DX K1ABC FN42").b(false).b(false).bytes,
          "Decode: new, QTime ms, snr, double dt, df, mode, message, low confidence, off air");
    check(Ft8Udp::clear(QStringLiteral("AetherSDR-FT8"), 3) == Raw(3, 3, "AetherSDR-FT8").bytes,
          "Clear (out): header only");
    check(Ft8Udp::close(QStringLiteral("AetherSDR-FT8"), 3) == Raw(3, 6, "AetherSDR-FT8").bytes, "Close: header only");

    // A model decode becomes a Decode message.
    const Ft8Udp::DecodeFields f = Ft8UdpServer::fieldsFor(sampleDecode());
    check(f.isNew && f.timeMs == 55515000 && f.snr == -7 && f.deltaFreq == 1172 && f.mode == QLatin1String("~")
              && f.message == QLatin1String("CQ DX K1ABC FN42") && !f.lowConfidence && !f.offAir
              && qAbs(f.deltaTime - 0.3) < 1e-6,
          "a model decode: time of the slot, snr, dt, df, mode ~, message");
    Ft8PocDecode ft4 = sampleDecode();   // WSJT-X sends the decode line's mode character: '+' for FT4
    ft4.mode = QStringLiteral("FT4");
    ft4.slotUtc = 150007;
    ft4.raw = QStringLiteral("150007  -7  0.3 1172 +  CQ DX K1ABC FN42");
    const Ft8Udp::DecodeFields f4 = Ft8UdpServer::fieldsFor(ft4);
    check(f4.mode == QLatin1String("+") && f4.timeMs == ((15 * 60 + 0) * 60 + 7) * 1000 && f4.message == f.message,
          "an FT4 decode: mode '+', the slot's truncated time");
    {
        Ft8Udp::StatusFields st4;
        st4.mode = st4.txMode = QStringLiteral("FT4");
        check(Ft8Udp::status(QStringLiteral("AetherSDR-FT8"), 3, st4)
                  != Ft8Udp::status(QStringLiteral("AetherSDR-FT8"), 3, Ft8Udp::StatusFields()),
              "the Status carries the mode name (FT4)");
    }
    Ft8PocDecode low = sampleDecode();
    low.message = QStringLiteral("CQ K1ABC FN42   ?");
    low.raw = QStringLiteral("152515  -7  0.3 1172 ~  CQ K1ABC FN42   ?");
    const Ft8Udp::DecodeFields lf = Ft8UdpServer::fieldsFor(low);
    check(lf.lowConfidence && lf.message == QLatin1String("CQ K1ABC FN42"), "jt9's '?' becomes the low-confidence flag");
}

void requestParsing()
{
    Ft8Udp::Request r;
    check(Ft8Udp::parse(request(3, "AetherSDR-FT8", [](Raw& x) { x.u8(2); }), &r) && r.type == Ft8Udp::Clear
              && r.clearWindow == 2 && r.id == QLatin1String("AetherSDR-FT8") && r.schema == 3,
          "Clear request: the window byte");
    check(Ft8Udp::parse(request(3, "AetherSDR-FT8"), &r) && r.type == Ft8Udp::Clear && r.clearWindow == 0,
          "a Clear without a window byte means Band Activity");
    check(Ft8Udp::parse(request(7, "AetherSDR-FT8"), &r) && r.type == Ft8Udp::Replay, "Replay request");
    check(Ft8Udp::parse(request(11, "AetherSDR-FT8", [](Raw& x) { x.str("GRID: em13ab"); }), &r)
              && r.type == Ft8Udp::Location && r.location == QLatin1String("GRID: em13ab"),
          "Location request: the string");
    check(Ft8Udp::parse(request(13, "AetherSDR-FT8", [](Raw& x) {
                            x.str("K1ABC").color(200, 50, 25).color(255, 255, 255).b(true);
                        }), &r)
              && r.type == Ft8Udp::HighlightCallsign && r.call == QLatin1String("K1ABC")
              && r.background == QColor(200, 50, 25) && r.foreground == QColor(255, 255, 255) && r.lastPeriodOnly,
          "Highlight Callsign request: call, background, foreground, last period only");
    check(Ft8Udp::parse(request(13, "AetherSDR-FT8", [](Raw& x) {
                            x.str("K1ABC").invalidColor().invalidColor().b(false);
                        }), &r)
              && !r.background.isValid() && !r.foreground.isValid(),
          "invalid colors read as invalid (a cancel)");
    check(!Ft8Udp::parse(QByteArray("not a message at all"), &r), "garbage is not a message");
    check(!Ft8Udp::parse(Raw(4, 7, "x").bytes, &r), "a schema newer than ours is refused, as WSJT-X does");
    check(!Ft8Udp::parse(Raw(3, 7, "x").bytes.left(10), &r), "a datagram cut off in the header is not a message");
    check(Ft8Udp::parse(request(99, "x"), &r) && r.type == Ft8Udp::MaximumType, "a type from the future is read as unknown");

    using D = Ft8Udp::Disposition;
    bool ok = true;
    for (Ft8Udp::Type t : {Ft8Udp::Replay, Ft8Udp::Clear, Ft8Udp::HighlightCallsign, Ft8Udp::Location, Ft8Udp::Reply,
                           Ft8Udp::HaltTx, Ft8Udp::FreeText, Ft8Udp::Configure})
        ok &= Ft8Udp::dispositionOf(t) == D::Accept;
    check(ok, "Replay, Clear, Highlight Callsign, Location, Reply, Halt Tx, Free Text and Configure are accepted");
    ok = true;
    for (Ft8Udp::Type t : {Ft8Udp::Close, Ft8Udp::SwitchConfiguration, Ft8Udp::AnnotationInfo})
        ok &= Ft8Udp::dispositionOf(t) == D::Refuse;
    check(ok, "Close, Switch Configuration and Annotation Info are refused");

    // The four new requests, written byte by byte from NetworkMessage.hpp (Reply :256, HaltTx :344,
    // FreeText :353, Configure :488); a QTime is the milliseconds since midnight.
    check(Ft8Udp::parse(request(4, "AetherSDR-FT8", [](Raw& x) {
                            x.u32(55515000).i32(-7).f64(0.25).u32(1172).str("~").str("CQ DX K1ABC FN42").b(true).u8(0x0a);
                        }), &r)
              && r.type == Ft8Udp::Reply && r.replyTimeMs == 55515000 && r.replySnr == -7 && r.replyDeltaTime == 0.25
              && r.replyDeltaFreq == 1172 && r.replyMode == QLatin1String("~")
              && r.replyMessage == QLatin1String("CQ DX K1ABC FN42") && r.replyLowConfidence && r.replyModifiers == 0x0a,
          "Reply request: time, snr, delta time, delta frequency, mode, message, low confidence, modifiers");
    check(Ft8Udp::parse(request(8, "AetherSDR-FT8", [](Raw& x) { x.b(true); }), &r) && r.type == Ft8Udp::HaltTx && r.haltAutoOnly,
          "Halt Tx request: auto only");
    check(Ft8Udp::parse(request(9, "AetherSDR-FT8", [](Raw& x) { x.str("TNX 73").b(false); }), &r)
              && r.type == Ft8Udp::FreeText && r.freeText == QLatin1String("TNX 73") && !r.freeTextSend,
          "Free Text request: text and send");
    check(Ft8Udp::parse(request(9, "AetherSDR-FT8", [](Raw& x) { x.str("X"); }), &r) && !r.freeTextSend,
          "...a missing send flag reads as false: QDataStream's bool after a short read, as in WSJT-X's reader (MessageClient.cpp:322)");
    check(Ft8Udp::parse(request(15, "AetherSDR-FT8", [](Raw& x) {
                            x.str("FT4").u32(0xffffffff).str("").b(false).u32(0xffffffff).u32(1234).str("W1AW").str("FN31").b(true);
                        }), &r)
              && r.type == Ft8Udp::Configure && r.cfgMode == QLatin1String("FT4") && r.cfgFrequencyTolerance == 0xffffffffu
              && r.cfgTrPeriod == 0xffffffffu && r.cfgRxDf == 1234 && r.cfgDxCall == QLatin1String("W1AW")
              && r.cfgDxGrid == QLatin1String("FN31") && r.cfgGenerateMessages && !r.cfgFastMode,
          "Configure request: mode, tolerance, submode, fast mode, T/R period, Rx DF, DX call, DX grid, generate");
    check(Ft8Udp::dispositionOf(Ft8Udp::Heartbeat) == D::Ignore && Ft8Udp::dispositionOf(Ft8Udp::Decode) == D::Ignore
              && Ft8Udp::dispositionOf(Ft8Udp::MaximumType) == D::Ignore,
          "a Heartbeat, a client's own message types and unknown types are not requests");

    check(Ft8Udp::validLocation(QStringLiteral("em13")) == QLatin1String("EM13")
              && Ft8Udp::validLocation(QStringLiteral("EM13ab")) == QLatin1String("EM13AB")
              && Ft8Udp::validLocation(QStringLiteral("GRID: FN31pr")) == QLatin1String("FN31PR")
              && Ft8Udp::validLocation(QStringLiteral("Grid:IO91")) == QLatin1String("IO91"),
          "a location: 4 or 6 character grid, with or without GRID:");
    check(Ft8Udp::validLocation(QStringLiteral("EM1")).isEmpty() && Ft8Udp::validLocation(QStringLiteral("ZZ99")).isEmpty()
              && Ft8Udp::validLocation(QStringLiteral("EM13yy")).isEmpty() && Ft8Udp::validLocation(QStringLiteral("40.1,-105.2")).isEmpty()
              && Ft8Udp::validLocation(QStringLiteral("EM13abcd")).isEmpty() && Ft8Udp::validLocation(QString()).isEmpty(),
          "anything else is not a location");
}

// ---- the server on a localhost socket ----------------------------------------------------

void sendsAndCloses()
{
    Peer peer;
    Ft8UdpServer server;
    server.setVersion(QStringLiteral("9.9"), QStringLiteral("test"));
    Ft8Udp::StatusFields st;
    st.dialHz = 7074000;
    st.deCall = QStringLiteral("K5PTB");
    server.setStatus(st);   // before start: kept, sent at start
    check(peer.received.isEmpty(), "nothing is sent before start()");
    server.setConfig(configFor(peer, false));
    check(server.start() && server.isRunning(), "start() opens the socket");
    check(waitFor([&] { return peer.count(0) >= 1 && peer.count(1) >= 1; }), "Heartbeat and Status arrive at start");
    check(peer.received.first() == Ft8Udp::heartbeat(QStringLiteral("AetherSDR-FT8"), 2, QStringLiteral("9.9"), QStringLiteral("test")),
          "the first datagram is the Heartbeat, schema 2, our version and revision");
    check(peer.last(1) == Ft8Udp::status(QStringLiteral("AetherSDR-FT8"), 2, st), "the kept Status is sent");

    const int statuses = peer.count(1);
    server.setStatus(st);
    st.decoding = true;
    server.setStatus(st);
    settle();
    check(peer.count(1) == statuses + 1, "an unchanged Status is not sent again; a changed one is");

    server.postDecode(sampleDecode());
    check(waitFor([&] { return peer.count(2) == 1; }), "a decode is sent as a Decode");
    check(peer.last(2) == Ft8Udp::decode(QStringLiteral("AetherSDR-FT8"), 2, Ft8UdpServer::fieldsFor(sampleDecode())),
          "... byte for byte the Decode message");
    server.postDecode(sampleDecode());
    check(waitFor([&] { return peer.count(2) == 2; }), "two identical decodes are two messages");

    server.postClear();
    check(waitFor([&] { return peer.count(3) == 1; }), "Band Activity erased: Clear");

    server.stop();
    check(waitFor([&] { return peer.count(6) == 1; }), "stop(): Close");
    check(!server.isRunning(), "stopped");
    server.postDecode(sampleDecode());
    settle();
    check(peer.count(2) == 2, "nothing is sent when stopped");

    // The destructor of a running server says Close too.
    Peer peer2;
    {
        Ft8UdpServer s2;
        s2.setConfig(configFor(peer2, false));
        s2.start();
        waitFor([&] { return peer2.count(0) >= 1; });
    }
    check(waitFor([&] { return peer2.count(6) == 1; }), "closing the program while running sends Close");
}

// WSJT-X's MessageClient: a new port is used from the next datagram on (set_server_port, MessageClient.cpp:564); a
// new server is looked up and greeted with a Heartbeat (set_server -> start, :108-131, :150-200); Close is sent only
// when the client goes away (closedown from the destructor, :57, :452), never on a settings change.
void settingsChangesSendNoClose()
{
    Peer a, b;
    Ft8UdpServer server;
    server.setConfig(configFor(a, false));
    check(server.start(), "started");
    check(waitFor([&] { return a.count(0) >= 1; }), "Heartbeat to the first server");

    server.setConfig(configFor(b, false));   // the same server, another port
    server.postDecode(sampleDecode());
    check(waitFor([&] { return b.count(2) == 1; }), "after a port change the next datagram goes to the new port");
    settle();
    check(a.count(6) == 0 && b.count(6) == 0, "a port change sends no Close, to either port");
    check(a.count(2) == 0 && b.count(0) == 0, "... nothing more to the old port, and no new Heartbeat (only the port changed)");

    Peer c{QHostAddress(QHostAddress::LocalHostIPv6)};
    Ft8PocConfig::Network v6;
    v6.udpServer = QStringLiteral("::1");
    v6.udpPort = c.port();
    server.setConfig(v6);
    check(waitFor([&] { return c.count(0) >= 1; }), "a new server is greeted with a Heartbeat");
    settle();
    check(a.count(6) == 0 && b.count(6) == 0 && c.count(6) == 0, "a server change sends no Close");

    Ft8PocConfig::Network off = v6;
    off.udpPort = 0;
    server.setConfig(off);
    settle();
    check(!server.isRunning() && c.count(6) == 0, "port 0 while running: sending stops, without Close");
    const int beats = a.count(0);
    server.setConfig(configFor(a, false));
    check(waitFor([&] { return a.count(0) > beats; }) && server.isRunning(),
          "a server set again while the tool runs starts sending at once, with a Heartbeat");
    server.stop();
    check(waitFor([&] { return a.count(6) == 1; }), "stop() (the window closes) still sends Close");
    Ft8PocConfig::Network again = configFor(b, false);
    server.setConfig(again);
    settle();
    check(!server.isRunning() && b.count(0) == 0, "after stop() a settings change starts nothing");
}

void notSentWhenOffOrBroadcast()
{
    Ft8UdpServer server;
    Ft8PocConfig::Network off;
    off.udpPort = 0;
    server.setConfig(off);
    check(!server.start() && !server.isRunning(), "port 0: nothing is sent");
    Ft8PocConfig::Network empty;
    empty.udpServer.clear();
    server.setConfig(empty);
    check(!server.start() && !server.isRunning(), "no server: nothing is sent");

    QString error;
    QObject::connect(&server, &Ft8UdpServer::error, [&](const QString& e) { error = e; });
    Ft8PocConfig::Network broadcast;
    broadcast.udpServer = QStringLiteral("255.255.255.255");
    server.setConfig(broadcast);
    server.start();
    check(!server.isRunning() && error.contains(QLatin1String("broadcast")), "the broadcast address is refused with a message");
}

void acceptsRequests()
{
    Peer peer;
    Ft8UdpServer server;
    server.setConfig(configFor(peer, true));
    int clearWindow = -1;
    QString call, grid;
    QColor bg, fg;
    bool last = false;
    int accepted = 0, refused = 0;
    QObject::connect(&server, &Ft8UdpServer::clearRequested, [&](int w) { clearWindow = w; });
    QObject::connect(&server, &Ft8UdpServer::highlightRequested, [&](const QString& c, const QColor& b, const QColor& f, bool l) {
        call = c; bg = b; fg = f; last = l;
    });
    QObject::connect(&server, &Ft8UdpServer::locationRequested, [&](const QString& g) { grid = g; });
    QObject::connect(&server, &Ft8UdpServer::requestAccepted, [&](int) { ++accepted; });
    QObject::connect(&server, &Ft8UdpServer::requestRefused, [&](int, const QString&) { ++refused; });
    server.start();
    waitFor([&] { return peer.count(0) >= 1; });

    peer.send(request(3, "AetherSDR-FT8", [](Raw& x) { x.u8(2); }));
    check(waitFor([&] { return clearWindow == 2; }), "Clear request reaches the owner with its window");
    peer.send(request(13, "AetherSDR-FT8", [](Raw& x) { x.str("K1ABC").color(200, 50, 25).color(0, 0, 0).b(true); }));
    check(waitFor([&] { return call == QLatin1String("K1ABC"); }) && bg == QColor(200, 50, 25) && fg == QColor(0, 0, 0) && last,
          "Highlight Callsign request reaches the owner");
    peer.send(request(11, "AetherSDR-FT8", [](Raw& x) { x.str("grid:em13ab"); }));
    check(waitFor([&] { return grid == QLatin1String("EM13AB"); }), "Location request: a valid grid");
    grid.clear();
    peer.send(request(11, "AetherSDR-FT8", [](Raw& x) { x.str("not a grid"); }));
    peer.send(request(13, "AetherSDR-FT8", [](Raw& x) { x.str("").color(1, 2, 3).color(1, 2, 3).b(false); }));
    settle();
    check(grid.isEmpty() && call == QLatin1String("K1ABC"), "an invalid location and an empty callsign are dropped");
    check(accepted == 3, "three requests were accepted");

    // The ones that would transmit or reconfigure.
    const int type[] = {14, 16, 6};
    for (int t : type) peer.send(request(quint32(t), "AetherSDR-FT8", [](Raw& x) { x.str("X").b(true); }));
    check(waitFor([&] { return refused == 3; }), "Switch Configuration, Annotation Info and Close are refused");
    check(accepted == 3 && server.isRunning(), "... and none of them is acted on (Close does not stop the tool)");

    // A request for another instance is not ours.
    clearWindow = -1;
    peer.send(request(3, "WSJT-X", [](Raw& x) { x.u8(0); }));
    settle();
    check(clearWindow == -1, "a request addressed to another id is ignored");

    // Heartbeats from the server are not requests, but carry the schema.
    check(server.schema() == 3, "the server's schema 3 is adopted (it was 2 before)");
}

// QSO Logged and Logged ADIF, byte by byte from NetworkMessage.hpp:296 and MessageClient.cpp:658-678.
void loggedMessages()
{
    Ft8Udp::QsoLoggedFields q;
    q.timeOff = QDateTime(QDate(2026, 12, 10), QTime(15, 24, 30), QTimeZone::UTC);
    q.dxCall = QStringLiteral("K1ABC");
    q.dxGrid = QStringLiteral("FN42");
    q.txFrequencyHz = 14075500;
    q.mode = QStringLiteral("FT8");
    q.reportSent = QStringLiteral("-05");
    q.reportReceived = QStringLiteral("-10");
    q.txPower = QStringLiteral("50");
    q.comments = QStringLiteral("hi");
    q.name = QStringLiteral("Bob");
    q.timeOn = QDateTime(QDate(2026, 12, 10), QTime(15, 23, 45), QTimeZone::UTC);
    q.operatorCall = QStringLiteral("K5ABC");
    q.myCall = QStringLiteral("K5PTB");
    q.myGrid = QStringLiteral("EM13");
    q.propMode = QStringLiteral("SAT");
    q.satellite = QStringLiteral("AO-91");
    q.satMode = QStringLiteral("B");
    q.freqRx = QStringLiteral("14.0741");
    // A QDateTime in the Qt 5.4 stream: the date as its Julian day (qint64), the time in milliseconds
    // (quint32), then the time spec byte (UTC is 1). 2026-12-10 is Julian day 2461385.
    const QByteArray expected = Raw(3, 5, "AetherSDR-FT8")
        .u64(2461385).u32(((15 * 60 + 24) * 60 + 30) * 1000).u8(1)   // Date & Time Off
        .str("K1ABC").str("FN42").u64(14075500).str("FT8").str("-05").str("-10").str("50").str("hi").str("Bob")
        .u64(2461385).u32(((15 * 60 + 23) * 60 + 45) * 1000).u8(1)   // Date & Time On
        .str("K5ABC").str("K5PTB").str("EM13").str("").str("").str("SAT").str("AO-91").str("B").str("14.0741")
        .bytes;
    check(Ft8Udp::qsoLogged(QStringLiteral("AetherSDR-FT8"), 3, q) == expected,
          "QSO Logged: every field in MessageClient::qso_logged's order, the times as UTC date-times");
    check(Ft8Udp::loggedAdif(QStringLiteral("AetherSDR-FT8"), 3, "<call:1>X <EOR>")
              == Raw(3, 12, "AetherSDR-FT8").str("<call:1>X <EOR>").bytes,
          "Logged ADIF: the text as one UTF-8 string");

    Peer peer;
    Ft8UdpServer server;
    server.setConfig(configFor(peer, false));
    server.start();
    waitFor([&] { return peer.count(0) >= 1; });
    server.postQsoLogged(q, "<call:5>K1ABC");
    check(waitFor([&] { return peer.count(5) == 1 && peer.count(12) == 1; }), "the server sends both messages");
    check(peer.last(12) == Ft8Udp::loggedAdif(QStringLiteral("AetherSDR-FT8"), 2, Ft8Log::loggedAdifText("<call:5>K1ABC")),
          "...and the ADIF one wraps the record in the header text (MessageClient.cpp:675)");
}

// Reply, Halt Tx, Free Text and Configure reach the owner only with Accept UDP requests on.
void actionableRequests()
{
    Peer peer;
    Ft8UdpServer server;
    server.setConfig(configFor(peer, true));
    Ft8Udp::Request reply, configure;
    int replies = 0, configures = 0, haltCount = 0, texts = 0;
    bool haltAuto = false, sent = false;
    QString text;
    QObject::connect(&server, &Ft8UdpServer::replyRequested, [&](const Ft8Udp::Request& r) { reply = r; ++replies; });
    QObject::connect(&server, &Ft8UdpServer::configureRequested, [&](const Ft8Udp::Request& r) { configure = r; ++configures; });
    QObject::connect(&server, &Ft8UdpServer::haltTxRequested, [&](bool a) { haltAuto = a; ++haltCount; });
    QObject::connect(&server, &Ft8UdpServer::freeTextRequested, [&](const QString& t, bool s) { text = t; sent = s; ++texts; });
    server.start();
    waitFor([&] { return peer.count(0) >= 1; });
    peer.send(request(4, "AetherSDR-FT8", [](Raw& x) { x.u32(55515000).i32(-7).f64(0.25).u32(1172).str("~").str("CQ DX K1ABC FN42").b(false).u8(2); }));
    peer.send(request(8, "AetherSDR-FT8", [](Raw& x) { x.b(true); }));
    peer.send(request(9, "AetherSDR-FT8", [](Raw& x) { x.str("TNX 73").b(true); }));
    peer.send(request(15, "AetherSDR-FT8", [](Raw& x) {
        x.str("").u32(0xffffffff).str("").b(false).u32(0xffffffff).u32(0xffffffff).str("").str("").b(false); }));
    check(waitFor([&] { return replies == 1 && haltCount == 1 && texts == 1 && configures == 1; }),
          "each of the four reaches the owner once");
    check(reply.replyMessage == QLatin1String("CQ DX K1ABC FN42") && reply.replyModifiers == 2 && haltAuto
              && text == QLatin1String("TNX 73") && sent && configure.cfgRxDf == 0xffffffffu,
          "...with its fields");

    // A request for another id, or with the setting off, is not passed on.
    peer.send(request(8, "WSJT-X", [](Raw& x) { x.b(false); }));
    settle();
    check(haltCount == 1, "a request for another id is ignored");
    server.setConfig(configFor(peer, false));
    peer.send(request(8, "AetherSDR-FT8", [](Raw& x) { x.b(false); }));
    settle();
    check(haltCount == 1, "with Accept UDP requests off, nothing is passed on");

    // The decode a Reply names: replyToCQ's search.
    Ft8PocDecode d = sampleDecode();
    Ft8Udp::Request r;
    Ft8Udp::parse(request(4, "AetherSDR-FT8", [](Raw& x) {
                      x.u32(55515000).i32(-7).f64(0.3).u32(1172).str("~").str("CQ DX K1ABC FN42").b(false).u8(0); }), &r);
    check(Ft8UdpServer::replyMatches(r, d), "Reply matches the decode with the same time, SNR, DT, offset, mode and text");
    Ft8Udp::Request other = r;
    other.replySnr = -8;
    check(!Ft8UdpServer::replyMatches(other, d), "...not with another SNR");
    other = r;
    other.replyMode = QStringLiteral("+");
    check(!Ft8UdpServer::replyMatches(other, d), "...not in another mode");
    other = r;
    other.replyMessage = QStringLiteral("CQ DX K1ABC FN43");
    check(!Ft8UdpServer::replyMatches(other, d), "...not with another text");
    other = r;
    other.replyTimeMs = 55530000;
    check(!Ft8UdpServer::replyMatches(other, d), "...not at another time");
    other = r;
    other.replyDeltaTime = -0.04;
    d.dt = 0.0;
    check(Ft8UdpServer::replyMatches(other, d), "a DT of -0.04 and 0.0 are both '0.0' (the -0.0 retry, :13298-13306)");
    d = sampleDecode();
    other = r;
    other.replyMessage = QStringLiteral("CQ DX K1ABC FN42 ? a2");
    check(Ft8UdpServer::replyMatches(other, d), "an AP tag and a '?' are not part of the text (:13287-13293)");
}

void ignoresRequestsWhenNotAccepting()
{
    Peer peer;
    Ft8UdpServer server;
    server.setConfig(configFor(peer, false));
    int events = 0;
    QObject::connect(&server, &Ft8UdpServer::requestAccepted, [&](int) { ++events; });
    QObject::connect(&server, &Ft8UdpServer::requestRefused, [&](int, const QString&) { ++events; });
    QObject::connect(&server, &Ft8UdpServer::clearRequested, [&](int) { ++events; });
    server.start();
    waitFor([&] { return peer.count(0) >= 1; });
    peer.send(request(3, "AetherSDR-FT8", [](Raw& x) { x.u8(0); }));
    peer.send(request(7, "AetherSDR-FT8"));
    peer.send(request(4, "AetherSDR-FT8", [](Raw& x) { x.u32(0).i32(0).f64(0).u32(0).str("~").str("CQ X1X").b(false).u8(0); }));
    peer.send(request(8, "AetherSDR-FT8", [](Raw& x) { x.b(false); }));
    settle();
    check(events == 0, "with Accept UDP requests off, no request is acted on or even reported");

    // Switching it on takes effect without a restart.
    server.setConfig(configFor(peer, true));
    peer.send(request(3, "AetherSDR-FT8", [](Raw& x) { x.u8(1); }));
    check(waitFor([&] { return events >= 2; }), "turning it on takes effect at once");
}

void replay()
{
    Peer peer;
    Ft8UdpServer server;
    server.setConfig(configFor(peer, true));
    Ft8Udp::StatusFields st;
    st.dialHz = 14074000;
    server.setStatus(st);
    server.start();
    waitFor([&] { return peer.count(1) >= 1; });
    Ft8PocDecode a = sampleDecode(), b = sampleDecode(), c = sampleDecode();
    b.message = QStringLiteral("W1AW K1ABC -10");
    c.message = QStringLiteral("K1ABC W1AW R-12");
    server.postDecode(a);
    server.postDecode(b);
    server.postDecode(c);
    waitFor([&] { return peer.count(2) == 3; });
    peer.received.clear();
    peer.send(request(7, "AetherSDR-FT8"));
    check(waitFor([&] { return peer.count(2) == 3 && peer.count(1) == 1; }),
          "Replay: the three decodes, then a Status");
    bool allOld = true;
    QStringList texts;
    for (const QByteArray& d : peer.received) {
        if (Peer::typeOf(d) != 2) continue;
        QDataStream ds(d);
        quint32 m, s, t;
        QByteArray id, mode, msg;
        bool isNew;
        quint32 ms, df;
        qint32 snr;
        double dt;
        ds >> m >> s >> t >> id >> isNew >> ms >> snr >> dt >> df >> mode >> msg;
        allOld &= !isNew && s == 3;
        texts.append(QString::fromUtf8(msg));
    }
    check(allOld && texts == QStringList({a.message, b.message, c.message}), "... in order, each with New = false");
    check(Peer::typeOf(peer.received.last()) == 1, "the Status comes after the decodes");

    // After a Clear there is nothing to replay.
    server.postClear();
    peer.received.clear();
    peer.send(request(7, "AetherSDR-FT8"));
    check(waitFor([&] { return peer.count(1) == 1; }) && peer.count(2) == 0, "after Clear, Replay sends only the Status");
}

// AetherSDR's own inbound client reading what we send.
void wsjtxClientReadsUs()
{
    quint16 port;
    {
        QUdpSocket probe;
        probe.bind(QHostAddress::LocalHost, 0);
        port = probe.localPort();
    }
    WsjtxClient client;
    client.initialize();
    client.startListening(QStringLiteral("127.0.0.1"), port);
    check(client.isListening(), "WsjtxClient listens on a localhost port");

    QList<DxSpot> spots;
    QList<WsjtxStatus> statuses;
    QStringList heartbeats, closes;
    QObject::connect(&client, &WsjtxClient::spotReceived, [&](const DxSpot& s) { spots.append(s); });
    QObject::connect(&client, &WsjtxClient::statusReceived, [&](const WsjtxStatus& s) { statuses.append(s); });
    QObject::connect(&client, &WsjtxClient::instanceHeartbeat, [&](const QString& id) { heartbeats.append(id); });
    QObject::connect(&client, &WsjtxClient::instanceClosed, [&](const QString& id) { closes.append(id); });

    Ft8UdpServer server;
    Ft8PocConfig::Network n;
    n.udpServer = QStringLiteral("127.0.0.1");
    n.udpPort = port;
    server.setConfig(n);
    Ft8Udp::StatusFields st;
    st.dialHz = 14074000;
    st.rxDf = 1500;
    st.txDf = 1500;
    server.setStatus(st);
    server.start();
    check(waitFor([&] { return !heartbeats.isEmpty() && !statuses.isEmpty(); }), "WsjtxClient sees our Heartbeat and Status");
    check(heartbeats.first() == QLatin1String("AetherSDR-FT8") && statuses.first().id == QLatin1String("AetherSDR-FT8")
              && qAbs(statuses.first().dialFreqHz - 14074000.0) < 1 && qAbs(statuses.first().rxFreqHz - 14075500.0) < 1
              && !statuses.first().transmitting && statuses.first().mode == QLatin1String("FT8"),
          "... its id, the dial, the Rx frequency (dial + Rx DF), not transmitting, mode FT8");

    server.postDecode(sampleDecode());
    check(waitFor([&] { return !spots.isEmpty(); }), "a decode becomes a spot");
    check(spots.size() == 1 && spots[0].dxCall == QLatin1String("K1ABC") && spots[0].snr == -7
              && qAbs(spots[0].freqMhz - 14.075172) < 1e-6 && spots[0].comment == QLatin1String("CQ DX K1ABC FN42"),
          "... the caller, the SNR, dial + df as the frequency, the message");

    Ft8PocDecode lowConf = sampleDecode();
    lowConf.message = QStringLiteral("CQ K2XYZ FN20 ?");
    lowConf.raw = QStringLiteral("152515  -7  0.3 1172 ~  CQ K2XYZ FN20 ?");
    server.postDecode(lowConf);
    server.postClear();
    settle();
    check(spots.size() == 1, "a low-confidence decode is not spotted, and a Clear does nothing to the client");

    server.stop();
    check(waitFor([&] { return !closes.isEmpty(); }) && closes.first() == QLatin1String("AetherSDR-FT8"),
          "stop(): WsjtxClient sees Close");
    client.stopListening();
}

void replayDoesNotRespot()
{
    // The same bytes with New = false, sent straight to a client, add no spot.
    quint16 port;
    {
        QUdpSocket probe;
        probe.bind(QHostAddress::LocalHost, 0);
        port = probe.localPort();
    }
    WsjtxClient client;
    client.initialize();
    client.startListening(QStringLiteral("127.0.0.1"), port);
    int spots = 0, statuses = 0;
    QObject::connect(&client, &WsjtxClient::spotReceived, [&](const DxSpot&) { ++spots; });
    QObject::connect(&client, &WsjtxClient::statusReceived, [&](const WsjtxStatus&) { ++statuses; });
    QUdpSocket out;
    Ft8Udp::StatusFields st;
    st.dialHz = 14074000;
    out.writeDatagram(Ft8Udp::status(QStringLiteral("AetherSDR-FT8"), 3, st), QHostAddress::LocalHost, port);
    waitFor([&] { return statuses == 1; });
    Ft8Udp::DecodeFields d = Ft8UdpServer::fieldsFor(sampleDecode());
    d.isNew = false;
    out.writeDatagram(Ft8Udp::decode(QStringLiteral("AetherSDR-FT8"), 3, d), QHostAddress::LocalHost, port);
    settle();
    check(spots == 0, "a replayed decode (New = false) is not spotted again");
    d.isNew = true;
    out.writeDatagram(Ft8Udp::decode(QStringLiteral("AetherSDR-FT8"), 3, d), QHostAddress::LocalHost, port);
    check(waitFor([&] { return spots == 1; }), "the same decode as new is spotted (so the test above is not vacuous)");
    client.stopListening();
}

} // namespace

// RFC #8044 condition 3: whom a request is taken from. Loop-back server: this machine only; another single host: only
// that host; a multicast group: this machine and its own subnets, never a host routed in from beyond.
void senderRules()
{
    QNetworkAddressEntry lan;
    lan.setIp(QHostAddress(QStringLiteral("192.168.1.10")));
    lan.setPrefixLength(24);
    QNetworkAddressEntry lo;
    lo.setIp(QHostAddress(QStringLiteral("127.0.0.1")));
    lo.setPrefixLength(8);
    const QList<QNetworkAddressEntry> local{lo, lan};
    const auto ok = [&](const char* server, const char* sender) {
        return Ft8UdpServer::senderAllowed(QHostAddress(QString::fromLatin1(server)), QHostAddress(QString::fromLatin1(sender)), local);
    };
    check(ok("127.0.0.1", "127.0.0.1") && ok("127.0.0.1", "::1"), "senders: a loop-back server takes this machine");
    check(!ok("127.0.0.1", "192.168.1.20") && !ok("127.0.0.1", "192.168.1.10"),
          "senders: ...and nothing from the network, not even this machine's LAN address");
    check(ok("192.168.1.50", "192.168.1.50") && ok("192.168.1.50", "::ffff:192.168.1.50"), "senders: a single host is taken");
    check(!ok("192.168.1.50", "192.168.1.51") && !ok("192.168.1.50", "127.0.0.1") && !ok("192.168.1.50", "10.0.0.5"),
          "senders: ...and no other host");
    check(ok("239.255.0.1", "127.0.0.1") && ok("239.255.0.1", "192.168.1.10") && ok("239.255.0.1", "192.168.1.77")
              && ok("239.255.0.1", "::ffff:192.168.1.77"),
          "senders: a multicast group takes this machine and its subnet");
    check(!ok("239.255.0.1", "10.0.0.5") && !ok("239.255.0.1", "8.8.8.8") && !ok("239.255.0.1", "192.168.2.77"),
          "senders: ...and no host beyond them");
    check(!Ft8UdpServer::senderAllowed(QHostAddress(QStringLiteral("239.255.0.1")), QHostAddress(), local),
          "senders: no address, nothing taken");
}

// ...and with a loop-back server the socket listens on the loop-back address only.
void bindsLoopback()
{
    Peer peer;
    Ft8UdpServer udp;
    udp.setConfig(configFor(peer, true));
    check(udp.start(), "bind: starts");
    auto* socket = udp.findChild<QUdpSocket*>();
    check(socket && socket->localAddress() == QHostAddress(QHostAddress::LocalHost),
          "bind: a loop-back server: the socket is on 127.0.0.1, not every interface");
    udp.stop();
}

// ...and the socket's path applies them: with the loop-back server, a request from a LAN address is not taken, the same
// from 127.0.0.1 is. (receive() is what the socket calls; nothing here leaves the loop-back address.)
void receivePathFilters()
{
    Peer peer;
    Ft8UdpServer server;
    server.setConfig(configFor(peer, true));
    int clears = 0;
    QObject::connect(&server, &Ft8UdpServer::clearRequested, [&](int) { ++clears; });
    check(server.start(), "receive: starts");
    const QByteArray clear = request(3, "AetherSDR-FT8", [](Raw& x) { x.u8(0); });
    server.receive(clear, QHostAddress(QStringLiteral("192.168.1.20")));
    check(clears == 0, "receive: a request from a LAN address is not taken by a loop-back server");
    server.receive(clear, QHostAddress(QHostAddress::LocalHost));
    check(clears == 1, "receive: ...the same from this machine is");

    // The log (Paul's Windows log, 2026-12-20: "UDP datagram from  ignored" several times a second). A read with no
    // sender is Windows' report of an unanswered send, not a message: dropped without a word. A stranger that keeps
    // sending is logged once a minute, not per datagram.
    static QStringList logged;
    logged.clear();
    const QtMessageHandler previous = qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& m) {
        if (m.contains(QLatin1String("ignored"))) logged << m;
    });
    for (int i = 0; i < 5; ++i) server.receive(clear, QHostAddress());
    const int afterNull = int(logged.size());
    for (int i = 0; i < 5; ++i) server.receive(clear, QHostAddress(QStringLiteral("192.168.1.21")));
    const int afterStranger = int(logged.size());
    server.receive(clear, QHostAddress(QStringLiteral("192.168.1.22")));
    qInstallMessageHandler(previous);
    check(afterNull == 0 && clears == 1, "receive: a read with no sender is dropped without a log line");
    check(afterStranger == 1 && logged.size() == 2 && clears == 1,
          "receive: a stranger sending five times is logged once; another stranger gets its own line");
    server.stop();
}

int main(int argc, char** argv)
{
    QStandardPaths::setTestModeEnabled(true);   // WsjtxClient writes a log under the config location
    QCoreApplication app(argc, argv);
    messageLayouts();
    requestParsing();
    sendsAndCloses();
    settingsChangesSendNoClose();
    notSentWhenOffOrBroadcast();
    acceptsRequests();
    loggedMessages();
    actionableRequests();
    ignoresRequestsWhenNotAccepting();
    replay();
    wsjtxClientReadsUs();
    replayDoesNotRespot();
    senderRules();
    bindsLoopback();
    receivePathFilters();
    return g_failures ? 1 : 0;
}
