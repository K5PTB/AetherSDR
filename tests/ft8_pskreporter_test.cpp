// The FT8/FT4 window's PSK Reporter spots: the IPFIX packets against the templates in WSJT-X's
// Network/PSKReporterIPFIX.cpp (expected bytes written by hand, and read back with a small parser of its own), the
// spot rules of MainWindow::pskPost, and WSJT-X's de-duplication, batching and timing with an injected clock.
// Opens sockets on the loopback address only; nothing is ever sent to pskreporter.info.

#include "models/Ft8ReceiveModel.h"
#include "models/Ft8ToolConfig.h"
#include "models/Ft8PskReporterIpfix.h"
#include "models/Ft8PskReporterSpotter.h"

#include <QCoreApplication>
#include <QTimeZone>
#include <QElapsedTimer>
#include <QNetworkDatagram>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QUdpSocket>

#include <cstdio>
#include <cstdlib>
#include <functional>

using namespace AetherSDR;
namespace Psk = AetherSDR::Ft8PskIpfix;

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

void settle(int ms = 150)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
}

// The safety rule: a config handed to a spotter in this file must point at loopback.
Ft8ToolConfig::PskReporter pointedAtLocalhost(quint16 port, bool tcp = false)
{
    Ft8ToolConfig::PskReporter c;
    c.enabled = true;
    c.tcp = tcp;
    c.host = QStringLiteral("127.0.0.1");
    c.port = port;
    if (c.host != QLatin1String("127.0.0.1")) std::abort();
    return c;
}

// ---- big-endian by hand ----------------------------------------------------------------

QByteArray b(std::initializer_list<int> bytes)
{
    QByteArray r;
    for (int v : bytes) r.append(char(v));
    return r;
}
QByteArray u16(int v) { return b({(v >> 8) & 0xff, v & 0xff}); }
QByteArray u32(quint32 v) { return b({int(v >> 24) & 0xff, int(v >> 16) & 0xff, int(v >> 8) & 0xff, int(v) & 0xff}); }
QByteArray str(const char* s) { return b({int(strlen(s))}) + QByteArray(s); }

// A field specifier of PEN 30351 (0x00007689), enterprise bit set.
QByteArray fieldSpec(int id, int len) { return u16(0x8000 + id) + u16(len) + u32(30351); }

// What descriptorSets() must be: PSKReporterIPFIX.cpp:73-135.
QByteArray expectedDescriptors()
{
    QByteArray sender = u16(2) + u16(0) + u16(0x50e3) + u16(7)
        + fieldSpec(1, 0xffff) + fieldSpec(5, 5) + fieldSpec(6, 1) + fieldSpec(10, 0xffff)
        + fieldSpec(3, 0xffff) + fieldSpec(11, 1) + u16(150) + u16(4);
    sender += QByteArray((4 - sender.size() % 4) % 4, '\0');
    sender[2] = char(sender.size() >> 8);
    sender[3] = char(sender.size() & 0xff);
    QByteArray receiver = u16(3) + u16(0) + u16(0x50e2) + u16(5) + u16(1)
        + fieldSpec(2, 0xffff) + fieldSpec(4, 0xffff) + fieldSpec(8, 0xffff) + fieldSpec(9, 0xffff)
        + fieldSpec(13, 0xffff);
    receiver += QByteArray((4 - receiver.size() % 4) % 4, '\0');
    receiver[2] = char(receiver.size() >> 8);
    receiver[3] = char(receiver.size() & 0xff);
    return sender + receiver;
}

// ---- an independent reader of one message ------------------------------------------------

struct Parsed {
    bool ok = false;
    int version = 0, length = 0;
    quint32 exportTime = 0, sequence = 0, observation = 0;
    QByteArray templates;   // template and options-template sets, verbatim
    QList<QByteArray> receiverRecords;
    QList<QByteArray> spotRecords;
};

int rd16(const QByteArray& d, int at) { return (quint8(d[at]) << 8) | quint8(d[at + 1]); }
quint32 rd32(const QByteArray& d, int at) { return (quint32(rd16(d, at)) << 16) | quint32(rd16(d, at + 2)); }

Parsed parse(const QByteArray& d)
{
    Parsed p;
    if (d.size() < 16) return p;
    p.version = rd16(d, 0);
    p.length = rd16(d, 2);
    p.exportTime = rd32(d, 4);
    p.sequence = rd32(d, 8);
    p.observation = rd32(d, 12);
    if (p.length != d.size() || p.length % 4 != 0) return p;
    int at = 16;
    while (at < d.size()) {
        const int id = rd16(d, at), len = rd16(d, at + 2);
        if (len < 4 || len % 4 != 0 || at + len > d.size()) return p;
        const QByteArray body = d.mid(at + 4, len - 4);
        if (id == 2 || id == 3) p.templates.append(d.mid(at, len));
        else if (id == 0x50e2) p.receiverRecords.append(body);
        else if (id == 0x50e3) {
            // The records are back to back; a trailing run of zero bytes is padding.
            p.spotRecords.append(body);
        } else return p;
        at += len;
    }
    p.ok = true;
    return p;
}

// One sender record's fields, read by the template's order. Returns the byte count used.
struct SpotFields { QString call, mode, locator; qint64 freq = 0; int snr = 0; int source = 0; quint32 time = 0; int used = 0; };
SpotFields readSpot(const QByteArray& d, int at)
{
    SpotFields f;
    const int start = at;
    auto readStr = [&](QString& out) { const int n = quint8(d[at++]); out = QString::fromUtf8(d.mid(at, n)); at += n; };
    readStr(f.call);
    f.freq = (qint64(quint8(d[at])) << 32) | rd32(d, at + 1);
    at += 5;
    f.snr = qint8(d[at++]);
    readStr(f.mode);
    readStr(f.locator);
    f.source = quint8(d[at++]);
    f.time = rd32(d, at);
    at += 4;
    f.used = at - start;
    return f;
}

Psk::Spot spot(const char* call, const char* grid, int snr, qint64 freq, qint64 timeS = 1'800'000'000)
{
    Psk::Spot s;
    s.callsign = QString::fromLatin1(call);
    s.locator = QString::fromLatin1(grid);
    s.snr = snr;
    s.frequencyHz = freq;
    s.mode = QStringLiteral("FT8");
    s.time = QDateTime::fromSecsSinceEpoch(timeS, QTimeZone::UTC);
    return s;
}

const Psk::Receiver kReceiver{QStringLiteral("K9XYZ"), QStringLiteral("EN61"),
                              QStringLiteral("AetherSDR 26.12.2 FT8 (jt9)"), QStringLiteral("Vertical"),
                              QStringLiteral("N/A (AetherSDR)")};

QByteArray expectedReceiverSet()
{
    QByteArray s = u16(0x50e2) + u16(0) + str("K9XYZ") + str("EN61") + str("AetherSDR 26.12.2 FT8 (jt9)")
                   + str("Vertical") + str("N/A (AetherSDR)");
    s += QByteArray((4 - s.size() % 4) % 4, '\0');
    s[2] = char(s.size() >> 8);
    s[3] = char(s.size() & 0xff);
    return s;
}

// ---- packets ------------------------------------------------------------------------------

void templatesMatchWsjtx()
{
    check(Psk::descriptorSets() == expectedDescriptors(),
          "the two templates are byte for byte WSJT-X's (0x50e3 sender, 0x50e2 receiver, PEN 30351)");
}

void onePacketLayout()
{
    const QList<Psk::Spot> spots = {spot("W9XYZ", "EN52", -12, 14'074'000 + 1500), spot("JA1ABC", "", 3, 14'074'000 + 2200)};
    const auto packets = Psk::buildPackets(kReceiver, spots, true, 40, 0xdeadbeef, 1'800'000'100, Psk::kMaxUdpPayload);
    check(packets.size() == 1 && packets[0].spotCount == 2, "two spots fit one UDP packet");
    const QByteArray& m = packets[0].payload;
    const Parsed p = parse(m);
    check(p.ok && p.version == 10 && p.exportTime == 1'800'000'100 && p.sequence == 40 && p.observation == 0xdeadbeef,
          "header: IPFIX 10, export time, sequence, observation id");
    check(p.templates == expectedDescriptors(), "the templates ride in the first message");
    check(p.receiverRecords.size() == 1 && m.contains(expectedReceiverSet()),
          "the receiver set is call, grid, software, antenna, rig as length-prefixed strings, padded");
    check(p.spotRecords.size() == 1, "one sender set");
    const QByteArray body = p.spotRecords[0];
    const SpotFields a = readSpot(body, 0);
    const SpotFields c = readSpot(body, a.used);
    check(a.call == "W9XYZ" && a.freq == 14'075'500 && a.snr == -12 && a.mode == "FT8" && a.locator == "EN52"
              && a.source == 1 && a.time == 1'800'000'000,
          "sender record: call, 5-byte frequency, signed SNR, mode, locator, source 1, seconds");
    check(c.call == "JA1ABC" && c.locator.isEmpty() && c.snr == 3 && c.freq == 14'076'200,
          "a CQ without a grid has an empty locator");
    // The bytes of the first record, by hand.
    const QByteArray want = str("W9XYZ") + b({0x00}) + u32(14'075'500) + b({0xf4}) + str("FT8") + str("EN52") + b({1})
                            + u32(1'800'000'000);
    check(body.left(want.size()) == want, "the first sender record, byte for byte");
    // Frequencies above 2^32 Hz use the fifth byte.
    const auto big = Psk::buildPackets(kReceiver, {spot("A1B", "", 0, (qint64(1) << 32) + 7)}, false, 0, 1, 2, Psk::kMaxUdpPayload);
    const Parsed pb = parse(big[0].payload);
    check(pb.ok && readSpot(pb.spotRecords[0], 0).freq == (qint64(1) << 32) + 7, "the frequency's fifth byte");
    check(pb.templates.isEmpty(), "no templates unless asked");
}

void emptyAndSplit()
{
    const auto empty = Psk::buildPackets(kReceiver, {}, false, 9, 1, 2, Psk::kMaxUdpPayload);
    const Parsed pe = parse(empty[0].payload);
    check(empty.size() == 1 && empty[0].spotCount == 0 && pe.ok && pe.spotRecords.isEmpty() && pe.receiverRecords.size() == 1,
          "no spots: one receiver-only message (the keep-alive)");

    QList<Psk::Spot> many;
    for (int i = 0; i < 200; ++i) many.append(spot(QByteArray("K1ABC").append(char('A' + i % 26)).constData(), "FN42", -i % 30, 7'074'000 + i));
    const auto packets = Psk::buildPackets(kReceiver, many, true, 100, 5, 6, Psk::kMaxUdpPayload);
    bool sizes = packets.size() > 1;
    int total = 0;
    quint32 expectSeq = 100;
    bool seqs = true, firstOnlyTemplates = true;
    for (int i = 0; i < packets.size(); ++i) {
        sizes &= packets[i].payload.size() <= Psk::kMaxUdpPayload;
        const Parsed p = parse(packets[i].payload);
        seqs &= p.ok && p.sequence == expectSeq && p.receiverRecords.size() == 1;
        firstOnlyTemplates &= (i == 0) == !p.templates.isEmpty();
        expectSeq += quint32(packets[i].spotCount);
        total += packets[i].spotCount;
    }
    check(sizes && total == 200, "200 spots split over several packets, each within 952 bytes");
    check(seqs, "each packet's sequence number counts the spots before it; each repeats the receiver");
    check(firstOnlyTemplates, "only the first packet carries the templates");
    const auto tcp = Psk::buildPackets(kReceiver, many, true, 0, 5, 6, Psk::kMaxTcpPayload);
    check(tcp.size() == 1 && tcp[0].spotCount == 200, "TCP's larger payload keeps them in one packet");

    // Over-long strings are cut on a character boundary at the template's limit.
    Psk::Receiver r = kReceiver;
    r.antenna = QString(200, QChar(0x00e9));   // two bytes each
    const auto cut = Psk::buildPackets(r, {}, false, 0, 1, 2, Psk::kMaxUdpPayload);
    const QByteArray set = parse(cut[0].payload).receiverRecords.value(0);
    // The antenna is the fourth string: 6+5+28+... find it by walking.
    int at = 0;
    for (int i = 0; i < 3; ++i) at += 1 + quint8(set[at]);
    check(quint8(set[at]) == 128 && QString::fromUtf8(set.mid(at + 1, 128)) == QString(64, QChar(0x00e9)),
          "an antenna longer than 128 bytes is cut at 128, on a character boundary");
}

// ---- the spot rules ----------------------------------------------------------------------

Ft8Decode decode(const char* message, int snr = -5, int hz = 1500, double dialMhz = 14.074, const char* rawTail = "")
{
    Ft8Decode d;
    d.slotStartMs = 1'800'000'000'000LL;
    d.dialMhz = dialMhz;
    d.snr = snr;
    d.hz = hz;
    d.message = QString::fromLatin1(message);
    d.raw = QStringLiteral("123000 %1  0.1 %2 ~  %3 %4").arg(snr).arg(hz).arg(d.message, QString::fromLatin1(rawTail)).trimmed();
    return d;
}

void spotRules()
{
    const QString me = QStringLiteral("K9XYZ"), grid = QStringLiteral("EN61");
    auto spotOf = [&](const Ft8Decode& d) { return Ft8PskReporterSpotter::spotFor(d, QStringLiteral("FT8"), me, grid); };
    auto s = spotOf(decode("CQ W9XYZ EN52"));
    check(s && s->callsign == "W9XYZ" && s->locator == "EN52" && s->frequencyHz == 14'075'500 && s->snr == -5
              && s->mode == "FT8" && s->time.toSecsSinceEpoch() == 1'800'000'000,
          "a CQ with a grid: the sender, its grid, dial plus audio offset, the slot time");
    s = spotOf(decode("K1ABC W9XYZ EN52"));
    check(s && s->callsign == "W9XYZ" && s->locator == "EN52", "a reply with a grid is spotted");
    s = spotOf(decode("CQ DX W9XYZ EN52"));
    check(s && s->callsign == "W9XYZ", "a directional CQ names the sender, not the tag");
    s = spotOf(decode("CQ POTA W9XYZ"));
    check(s && s->callsign == "W9XYZ" && s->locator.isEmpty(), "a CQ without a grid is still spotted");
    check(!spotOf(decode("K1ABC W9XYZ -12")), "a signal report with no grid and no CQ is not spotted");
    check(!spotOf(decode("K1ABC W9XYZ RR73")), "RR73 is not a grid");
    check(!spotOf(decode("K1ABC W9XYZ 73")), "73 is not spotted");
    check(!spotOf(decode("CQ <W9XYZ> EN52")), "a hashed call is not spotted");
    check(!spotOf(decode("TNX BOB 73 GL")), "free text is not spotted");
    check(!spotOf(decode("CQ W9XYZ EN52", -5, 1500, 14.074, "?")), "a low-confidence decode ('?') is not spotted");
    check(!spotOf(decode("CQ W9XYZ EN52", -5, 1500, 0.0)), "no slice, no dial, no spot");
    check(!spotOf(decode("K9XYZ W9XYZ EN61")), "our call and our grid in one message: the self-spot guard");
    check(spotOf(decode("K9XYZ W9XYZ -12")) == std::nullopt, "a report to us has no grid");
    check(spotOf(decode("CQ W9XYZ EN52")).has_value(), "the grid guard needs both our call and our grid");
    check(Ft8PskReporterSpotter::antennaForBand({{"20m", "Dipole"}, {"40m", "Vertical"}, {"20m", "Beam"}},
                                                QStringLiteral("20m")) == "Dipole"
              && Ft8PskReporterSpotter::antennaForBand({{"20m", "Dipole"}}, QStringLiteral("17m")).isEmpty(),
          "the antenna is the first Station Information row for the band, else empty");
}

// ---- the spotter -------------------------------------------------------------------------

struct Fixture {
    qint64 nowMs = 1'800'000'000'000LL;
    Ft8PskReporterSpotter spotter;
    QUdpSocket receiver;
    QList<QByteArray> got;
    Fixture()
    {
        receiver.bind(QHostAddress::LocalHost, 0);
        QObject::connect(&receiver, &QUdpSocket::readyRead, [this] {
            while (receiver.hasPendingDatagrams()) got.append(receiver.receiveDatagram().data());
        });
        spotter.setClock([this] { return nowMs; });
        spotter.setObservationId(0x01020304);
        spotter.setProgramInfo(QStringLiteral("AetherSDR test FT8 (jt9)"));
        spotter.setLocalStation(QStringLiteral("K9XYZ"), QStringLiteral("EN61"), QStringLiteral("Vertical"), QStringLiteral("N/A (AetherSDR)"));
        spotter.setConfig(pointedAtLocalhost(receiver.localPort()));
        spotter.start();
        // A UDP socket "connects" after the (immediate) lookup of an address literal.
        settle(50);
    }
    void advance(int seconds) { nowMs += qint64(seconds) * 1000; }
    void drain() { settle(120); }
};

void defaultsAreWsjtxs()
{
    const Ft8ToolConfig c;
    check(!c.pskReporter.enabled && !c.pskReporter.tcp && c.pskReporter.host == "report.pskreporter.info"
              && c.pskReporter.port == 4739,
          "defaults: off, UDP, report.pskreporter.info:4739 (WSJT-X's)");
    // Disabled means nothing is queued and nothing sent, even pointed at a socket.
    Ft8PskReporterSpotter s;
    s.setLocalStation("K9XYZ", "EN61", "", "");
    check(!s.addDecode(decode("CQ W9XYZ EN52"), "FT8") && s.pendingCount() == 0, "a spotter that is not running queues nothing");
}

void guards()
{
    Fixture f;
    check(f.spotter.addDecode(decode("CQ W9XYZ EN52"), "FT8") && f.spotter.pendingCount() == 1, "a decode is queued when running");
    Ft8Decode saved = decode("CQ W1AW FN31");
    saved.replayed = true;
    check(!f.spotter.addDecode(saved, "FT8"), "a decode of a saved file: never spot");
    f.spotter.setLocalStation("", "EN61", "", "");
    check(!f.spotter.addDecode(decode("CQ W1AW FN31"), "FT8"), "no My Call: never spot");
    f.spotter.setLocalStation("K9XYZ", "", "", "");
    check(!f.spotter.addDecode(decode("CQ W1AW FN31"), "FT8"), "no My Grid: never spot");
    f.spotter.setLocalStation("K9XYZ", "EN61", "", "");
    auto off = pointedAtLocalhost(f.receiver.localPort());
    off.enabled = false;
    f.spotter.setConfig(off);
    check(!f.spotter.addDecode(decode("CQ W1AW FN31"), "FT8"), "disabled: never spot");
}

void dedupe()
{
    Fixture f;
    auto& s = f.spotter;
    s.addSpot(spot("W9XYZ", "EN52", -5, 14'075'000));
    s.addSpot(spot("W9XYZ", "EN52", -3, 14'075'010));
    check(s.pendingCount() == 1, "a repeat of a call within 5 minutes is dropped");
    f.advance(299);
    s.addSpot(spot("W9XYZ", "EN52", -3, 14'075'010));
    check(s.pendingCount() == 1, "still dropped at 299 s");
    f.advance(2);
    s.addSpot(spot("W9XYZ", "EN52", -3, 14'075'010));
    check(s.pendingCount() == 2, "spotted again after 5 minutes");
    s.addSpot(spot("K1ABC", "FN42", 0, 14'075'100));
    check(s.pendingCount() == 3, "another call is spotted");
    s.addSpot(spot("K1ABC", "FN42", 0, 50'313'000));
    s.addSpot(spot("K1ABC", "FN42", 0, 50'313'000));
    check(s.pendingCount() == 5, "above 49 MHz every spot goes out");
    f.advance(601);
    s.addSpot(spot("W9XYZ", "EN52", -3, 14'075'010));
    s.addSpot(spot("W9XYZ", "EN52", -3, 14'075'010));
    check(s.pendingCount() == 6, "the cache forgets after 10 minutes, then dedupes afresh");

    Fixture g;
    bool overflow = true;
    for (int i = 0; i < Ft8PskReporterSpotter::kMaxPendingSpots + 5; ++i)
        overflow &= g.spotter.addSpot(spot("K1ABC", "FN42", 0, 50'313'000 + i)) == (i < Ft8PskReporterSpotter::kMaxPendingSpots);
    check(overflow && g.spotter.pendingCount() == Ft8PskReporterSpotter::kMaxPendingSpots,
          "the queue holds 2048 spots; the oldest are dropped and addSpot says so");
}

void timingAndSend()
{
    Fixture f;
    auto& s = f.spotter;
    s.addDecode(decode("CQ W9XYZ EN52", -12, 1500), "FT8");
    f.advance(120);
    s.poll();
    f.drain();
    check(f.got.isEmpty(), "nothing is sent before 121 s");
    f.advance(1);
    s.poll();
    check(waitFor([&] { return !f.got.isEmpty(); }), "the batch goes out at 121 s");
    const Parsed p = parse(f.got.value(0));
    check(p.ok && p.version == 10 && p.observation == 0x01020304 && p.sequence == 0 && p.exportTime == f.nowMs / 1000,
          "a well-formed IPFIX message arrives on the local socket, with our observation id");
    check(p.templates == expectedDescriptors() && p.receiverRecords.size() == 1 && p.spotRecords.size() == 1,
          "the first message carries the templates, the receiver and the spot");
    const SpotFields sf = readSpot(p.spotRecords[0], 0);
    check(sf.call == "W9XYZ" && sf.freq == 14'075'500 && sf.snr == -12 && sf.locator == "EN52", "the spot is what was decoded");
    check(s.pendingCount() == 0 && s.sequenceNumber() == 1, "the queue is empty and the sequence counted the spot");

    // The templates are sent three times over UDP, then not, with empty messages carrying them.
    f.got.clear();
    f.advance(121); s.poll(); f.drain();
    f.advance(121); s.poll(); f.drain();
    check(f.got.size() == 2 && parse(f.got[0]).templates == expectedDescriptors() && parse(f.got[1]).templates == expectedDescriptors(),
          "the 2nd and 3rd sends repeat the templates even with no spots");
    f.got.clear();
    f.advance(121); s.poll(); f.drain();
    check(f.got.isEmpty(), "then an empty queue sends nothing");
    s.addDecode(decode("CQ K1ABC FN42", -3, 1000), "FT8");
    f.advance(121); s.poll(); f.drain();
    check(f.got.size() == 1 && parse(f.got[0]).templates.isEmpty() && parse(f.got[0]).sequence == 1,
          "a later batch has no templates and the running sequence number");

    // Hourly the templates go again, three times.
    f.got.clear();
    f.advance(3600); s.poll(); f.drain();
    check(f.got.size() == 1 && parse(f.got[0]).templates == expectedDescriptors(), "after an hour the templates are re-sent");

    // flush(): a band change uploads what is queued, now.
    f.got.clear();
    s.addDecode(decode("CQ N0CALL DM79", -9, 1200), "FT8");
    s.flush();
    check(waitFor([&] { return !f.got.isEmpty(); }) && parse(f.got.last()).spotRecords.size() == 1, "flush() sends the queue at once");

    // stop(): sends the residue and closes.
    f.got.clear();
    s.addDecode(decode("CQ N1CALL FN31", -9, 1300), "FT8");
    s.stop();
    check(waitFor([&] { return !f.got.isEmpty(); }) && !s.isRunning(), "stop() sends what is queued");
    f.got.clear();
    f.advance(500); s.poll(); f.drain();
    check(f.got.isEmpty() && !s.addDecode(decode("CQ N2CALL FN31"), "FT8"), "a stopped spotter sends and queues nothing");
}

void tcp()
{
    QTcpServer server;
    server.listen(QHostAddress::LocalHost, 0);
    qint64 nowMs = 1'800'000'000'000LL;
    Ft8PskReporterSpotter s;
    s.setClock([&] { return nowMs; });
    s.setLocalStation("K9XYZ", "EN61", "Vertical", "N/A (AetherSDR)");
    s.setConfig(pointedAtLocalhost(server.serverPort(), true));
    s.start();
    check(waitFor([&] { return server.hasPendingConnections(); }), "TCP: the spotter connects to the local server");
    QTcpSocket* conn = server.nextPendingConnection();
    s.addDecode(decode("CQ W9XYZ EN52"), "FT8");
    nowMs += 121'000;
    s.poll();
    QByteArray data;
    check(waitFor([&] { settle(10); data += conn->readAll(); return data.size() >= 16 && parse(data).ok; }),
          "TCP: one well-formed message arrives");
    const Parsed p = parse(data);
    check(p.ok && p.templates == expectedDescriptors() && p.spotRecords.size() == 1, "TCP: templates and the spot");
    nowMs += 121'000;
    s.poll();
    settle(100);
    check(conn->readAll().isEmpty(), "TCP: the templates are sent once, so an empty queue sends nothing");

    // The server drops the connection: the next send connects again, and the spots waiting go out after it.
    conn->abort();
    settle(50);
    s.addDecode(decode("CQ K1ABC FN42"), "FT8");
    nowMs += 121'000;
    s.poll();
    check(waitFor([&] { return server.hasPendingConnections(); }), "TCP: it connects again after a drop");
    conn = server.nextPendingConnection();
    settle(50);
    nowMs += 121'000;
    s.poll();
    data.clear();
    check(conn && waitFor([&] { settle(10); data += conn->readAll(); return data.size() >= 16 && parse(data).ok; })
              && parse(data).spotRecords.size() == 1, "TCP: the spot queued during the outage is sent");

    // Stopping sends the last batch before it closes.
    s.addDecode(decode("CQ W1AW FN31"), "FT8");
    s.stop();
    data.clear();
    check(conn && waitFor([&] { settle(10); data += conn->readAll(); return data.size() >= 16 && parse(data).ok; }),
          "TCP: the last batch arrives when the window closes");
}

void configChange()
{
    Fixture f;
    auto& s = f.spotter;
    s.addDecode(decode("CQ W9XYZ EN52"), "FT8");
    QUdpSocket second;
    second.bind(QHostAddress::LocalHost, 0);
    QList<QByteArray> got2;
    QObject::connect(&second, &QUdpSocket::readyRead, [&] { while (second.hasPendingDatagrams()) got2.append(second.receiveDatagram().data()); });
    s.setConfig(pointedAtLocalhost(second.localPort()));
    settle(50);
    check(waitFor([&] { return !f.got.isEmpty(); }), "a new host or port flushes the queue to the old one first");
    s.addDecode(decode("CQ K1ABC FN42"), "FT8");
    s.flush();
    check(waitFor([&] { return !got2.isEmpty(); }), "then reconnects to the new one (and sends the templates again)");
    check(parse(got2.value(0)).templates == expectedDescriptors(), "a reconnect starts the templates over");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    templatesMatchWsjtx();
    onePacketLayout();
    emptyAndSplit();
    spotRules();
    defaultsAreWsjtxs();
    guards();
    dedupe();
    timingAndSend();
    tcp();
    configChange();
    return g_failures ? 1 : 0;
}
