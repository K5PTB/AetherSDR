// FT8 PoC, automation support (sprint item 17): the pieces that let the bridge drive the FT8/FT4 tool.
//   - the `ft8` verb's argument text, and reading saved slot .wav files (names, mode rule, folders);
//   - where a decode may go (Ft8PocDecode::to*): ALL.TXT, PSK Reporter, UDP Decode, the map;
//   - replay: two committed synthetic slot files (tests/fixtures/ft8_replay, made with Ft8TxWaveform and
//     ft8code) decoded by WSJT-X's own jt9 through the model's real receive path;
//   - inject: a simulated decode reaches the sequencer, and no file, spot or UDP client;
//   - worked-before from our own log at startup.
// Nothing here keys a radio, opens an audio device or reaches a real host: the spotter and the UDP server
// are pointed at 127.0.0.1, and jt9 runs from ~/wsjtx/build-jt9 (the replay half SKIPs without it).
//
//   ft8_automation_test --write-fixtures <dir>   regenerates the two .wav files (not run by ctest)
#include "core/AdifParser.h"
#include "core/DxccColorProvider.h"
#include "gui/Ft8QsoPanel.h"
#include "models/Ft8AutomationArgs.h"
#include "models/Ft8Jt9PocModel.h"
#include "models/Ft8Jt9Version.h"
#include "models/Ft8Log.h"
#include "models/Ft8PskReporterSpotter.h"
#include "models/Ft8ReplayFile.h"
#include "models/Ft8Saver.h"
#include "models/Ft8TxEncoder.h"
#include "models/Ft8TxWaveform.h"
#include "models/Ft8UdpServer.h"
#include "models/RadioModel.h"

#include "TestSettingsProfile.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkDatagram>
#include <QSignalSpy>
#include <QMap>
#include <QRegularExpression>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <QUdpSocket>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>

using namespace AetherSDR;

namespace {

int failures = 0;
// A part needing an installed WSJT-X (jt9, ft8code) skipped and nothing failed: exit 77, which ctest reports as skipped
// (RFC #8044); a failure anywhere still exits 1.
bool g_skippedWsjtx = false;

void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}

bool waitFor(const std::function<bool()>& done, int ms = 3000)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
    return done();
}

void settle(int ms = 150) { waitFor([] { return false; }, ms); }

// ---- the two fixtures -------------------------------------------------------------------------------

struct FixtureSpec {
    const char* file;
    const char* mode;
    const char* message;
    double f0;
    int seed;
};
const FixtureSpec kFt8Fixture{"261210_120000.wav", "FT8", "CQ K1ABC FN42", 1000.0, 11};
const FixtureSpec kFt4Fixture{"261210_120008.wav", "FT4", "CQ W1AW FN31", 1500.0, 12};

bool writeFixture(const FixtureSpec& f, const QString& dir, const QString& toolDir)
{
    const Ft8TxEncoding e = Ft8TxEncoder::encode(QLatin1String(f.mode), QLatin1String(f.message), toolDir);
    if (!e.ok) {
        std::printf("encoder: %s\n", qPrintable(e.error));
        return false;
    }
    const bool ft8 = QLatin1String(f.mode) == QLatin1String("FT8");
    const std::vector<float> wave = ft8TxWaveform(ft8 ? Ft8TxMode::Ft8 : Ft8TxMode::Ft4, e.tones, 12000.0, f.f0);
    // The whole slot: 15 s (FT8) or 7.5 s (FT4) at 12 kHz, the signal starting 0.5 s in, in noise of sigma 0.05 against
    // a signal peak of 0.1: about +7 dB in jt9's 2500 Hz reference.
    std::vector<qint16> pcm(size_t(ft8 ? 180000 : 90000));
    std::mt19937 rng(unsigned(f.seed));
    std::normal_distribution<double> noise(0.0, 0.05);
    const long first = 6000;
    for (size_t i = 0; i < pcm.size(); ++i) {
        double v = noise(rng);
        const long k = long(i) - first;
        if (k >= 0 && k < long(wave.size())) v += 0.1 * wave[size_t(k)];
        pcm[i] = qint16(std::lround(std::clamp(v, -1.0, 1.0) * 20000.0));
    }
    QFile out(QDir(dir).filePath(QLatin1String(f.file)));
    if (!out.open(QIODevice::WriteOnly)) return false;
    out.write(Ft8Saver::wavBytes(pcm));
    return true;
}

// ---- a localhost peer for the UDP server -------------------------------------------------------------

struct Peer {
    QUdpSocket socket;
    QList<QByteArray> got;
    Peer()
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

Ft8PocConfig::Network networkFor(const Peer& p)
{
    Ft8PocConfig::Network n;
    n.udpServer = QStringLiteral("127.0.0.1");
    n.udpPort = p.socket.localPort();
    return n;
}

// The safety rule of ft8_pskreporter_test: a spotter in this file points at loopback.
Ft8PocConfig::PskReporter pskAtLocalhost()
{
    Ft8PocConfig::PskReporter c;
    c.enabled = true;
    c.host = QStringLiteral("127.0.0.1");
    c.port = 9;   // discard: the queue is read, nothing is flushed
    if (c.host != QLatin1String("127.0.0.1")) std::abort();
    return c;
}

Ft8PocDecode liveDecode()
{
    Ft8PocDecode d;
    d.mode = QStringLiteral("FT8");
    d.slotUtc = 120000;
    d.slotStartMs = 1'800'000'000'000LL;
    d.dialMhz = 14.074;
    d.snr = -5;
    d.hz = 1500;
    d.message = QStringLiteral("CQ K1ABC FN42");
    d.raw = QStringLiteral("120000  -5  0.1 1500 ~  CQ K1ABC FN42");
    return d;
}

QString readAll(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromLatin1(f.readAll()) : QString();
}

// ---- pure ---------------------------------------------------------------------------------------------

void argumentText()
{
    Ft8AutomationArgs::Inject i;
    QString why;
    check(Ft8AutomationArgs::parseInject(QStringLiteral("\"CQ K1ABC FN42\""), &i, &why)
              && i.message == QLatin1String("CQ K1ABC FN42") && i.snr == -10 && i.hz == -1 && !i.nextSlot && i.dt == 0.0,
          "inject: a quoted message with the defaults (snr -10, dt 0, the Rx offset, this slot)");
    check(Ft8AutomationArgs::parseInject(QStringLiteral("\"K5PTB W1AW -07\" --snr -3 --dt 0.4 --hz 1200 --slot next"), &i, &why)
              && i.message == QLatin1String("K5PTB W1AW -07") && i.snr == -3 && i.dt == 0.4 && i.hz == 1200 && i.nextSlot,
          "inject: every option");
    check(Ft8AutomationArgs::parseInject(QStringLiteral("CQ K1ABC FN42 --snr 4"), &i, &why)
              && i.message == QLatin1String("CQ K1ABC FN42") && i.snr == 4,
          "inject: an unquoted message runs to the first option");
    check(!Ft8AutomationArgs::parseInject(QString(), &i, &why) && !why.isEmpty(), "inject: no message is refused");
    check(!Ft8AutomationArgs::parseInject(QStringLiteral("\"CQ"), &i, &why), "inject: an open quote is refused");
    check(!Ft8AutomationArgs::parseInject(QStringLiteral("\"CQ K1ABC\" --snr 99"), &i, &why)
              && !Ft8AutomationArgs::parseInject(QStringLiteral("\"CQ K1ABC\" --slot later"), &i, &why)
              && !Ft8AutomationArgs::parseInject(QStringLiteral("\"CQ K1ABC\" --bogus 1"), &i, &why)
              && !Ft8AutomationArgs::parseInject(QStringLiteral("\"CQ K1ABC\" --snr"), &i, &why),
          "inject: a bad value, slot, option or a missing value is refused");
    Ft8AutomationArgs::Replay r;
    check(Ft8AutomationArgs::parseReplay(QStringLiteral("/tmp/a b/261210_120000.wav"), &r, &why)
              && r.path == QLatin1String("/tmp/a b/261210_120000.wav") && !r.all,
          "replay: a path with a space");
    check(Ft8AutomationArgs::parseReplay(QStringLiteral("\"/tmp/x\" --all"), &r, &why) && r.path == QLatin1String("/tmp/x") && r.all,
          "replay: --all and a quoted path");
    check(!Ft8AutomationArgs::parseReplay(QStringLiteral("--all"), &r, &why), "replay: no path is refused");
}

void replayFiles()
{
    qint64 ms = 0;
    check(Ft8Replay::parseName(QStringLiteral("261210_120000.wav"), &ms)
              && ms == QDateTime(QDate(2026, 12, 10), QTime(12, 0, 0), QTimeZone::UTC).toMSecsSinceEpoch(),
          "the slot time comes from the file name (yyMMdd_hhmmss, UTC, 20yy)");
    check(!Ft8Replay::parseName(QStringLiteral("261310_120000.wav"), &ms) && !Ft8Replay::parseName(QStringLiteral("cq.wav"), &ms)
              && !Ft8Replay::parseName(QStringLiteral("261210_120000.wav.bak"), &ms),
          "a bad date or name is refused");
    // Ft8Saver::wavFileName's own output (the FT4 :07.5 slot is named :08) is what is read back.
    const qint64 ft4Slot = QDateTime(QDate(2026, 12, 10), QTime(12, 0, 7, 500), QTimeZone::UTC).toMSecsSinceEpoch();
    check(Ft8Replay::parseName(Ft8Saver::wavFileName(ft4Slot), &ms)
              && ms == QDateTime(QDate(2026, 12, 10), QTime(12, 0, 8), QTimeZone::UTC).toMSecsSinceEpoch(),
          "an FT4 slot's file reads back as :08 (the name the saver wrote)");

    QString rule;
    check(Ft8Replay::modeForSamples(180000, Ft8Mode::Ft4, &rule) == Ft8Mode::Ft8 && rule.contains(QLatin1String("FT8")),
          "mode rule: 180000 samples is a 15 s slot, FT8, whatever the current mode");
    check(Ft8Replay::modeForSamples(72576, Ft8Mode::Ft8, &rule) == Ft8Mode::Ft4 && Ft8Replay::modeForSamples(90000, Ft8Mode::Ft8, &rule) == Ft8Mode::Ft4,
          "mode rule: 72576 (FT4's saved length) and 90000 samples are FT4");
    check(Ft8Replay::modeForSamples(120000, Ft8Mode::Ft4, &rule) == Ft8Mode::Ft4 && rule.contains(QLatin1String("ambiguous"))
              && Ft8Replay::modeForSamples(120000, Ft8Mode::Ft8, &rule) == Ft8Mode::Ft8,
          "mode rule: any other length is ambiguous and keeps the current mode, and the rule says so");

    QTemporaryDir dir;
    const std::vector<qint16> pcm(180000, 7);
    for (const char* name : {"261210_120000.wav", "261210_120015.wav", "261210_120030.wav", "notes.wav"}) {
        QFile f(dir.filePath(QLatin1String(name)));
        f.open(QIODevice::WriteOnly);
        f.write(Ft8Saver::wavBytes(pcm));
    }
    std::vector<qint16> back;
    QString why;
    check(Ft8Replay::readWav(dir.filePath(QStringLiteral("261210_120000.wav")), &back, &why) && back == pcm, "a saved .wav reads back sample for sample");
    {
        QFile f(dir.filePath(QStringLiteral("261210_999999.wav")));
        f.open(QIODevice::WriteOnly);
        f.write("RIFFxxxxWAVE");
    }
    check(!Ft8Replay::readWav(dir.filePath(QStringLiteral("261210_999999.wav")), &back, &why) && !why.isEmpty(), "a file that is not 12 kHz PCM is refused");
    QFile::remove(dir.filePath(QStringLiteral("261210_999999.wav")));
    check(Ft8Replay::filesFor(dir.path(), false, &why).size() == 3, "a folder is every yyMMdd_hhmmss.wav in it, and nothing else");
    check(Ft8Replay::filesFor(dir.filePath(QStringLiteral("261210_120015.wav")), false, &why).size() == 1, "a file is itself");
    const QStringList rest = Ft8Replay::filesFor(dir.filePath(QStringLiteral("261210_120015.wav")), true, &why);
    check(rest.size() == 2 && rest.first().endsWith(QLatin1String("120015.wav")) && rest.last().endsWith(QLatin1String("120030.wav")),
          "--all: the file and the ones after it (WSJT-X's Decode remaining files in directory)");
    check(Ft8Replay::filesFor(dir.filePath(QStringLiteral("notes.wav")), false, &why).isEmpty() && !why.isEmpty()
              && Ft8Replay::filesFor(dir.filePath(QStringLiteral("nope.wav")), false, &why).isEmpty(),
          "a name that is not a slot's, or a missing file, is refused");
}

// ---- where a decode may go ------------------------------------------------------------------------------

void decodeSinks()
{
    Ft8PocDecode live = liveDecode();
    Ft8PocDecode replay = liveDecode();
    replay.replayed = true;
    Ft8PocDecode sim = liveDecode();
    sim.simulated = true;
    check(live.toAllTxt() && live.toPskReporter() && live.toUdpDecode() && live.toMap(), "a live decode reaches every sink");
    check(replay.toAllTxt() && !replay.toPskReporter() && replay.toUdpDecode() && replay.toMap(),
          "a replayed decode reaches ALL.TXT, UDP (as off-air) and the map, never PSK Reporter");
    check(!sim.toAllTxt() && !sim.toPskReporter() && !sim.toUdpDecode() && !sim.toMap(),
          "a simulated decode reaches none of ALL.TXT, PSK Reporter, UDP and the map");

    // PSK Reporter: the spotter queues the live decode and refuses the other two.
    Ft8PskReporterSpotter spotter;
    spotter.setConfig(pskAtLocalhost());
    spotter.setLocalStation(QStringLiteral("K5PTB"), QStringLiteral("EM10"), QString(), QString());
    spotter.start();
    check(spotter.isRunning(), "the spotter runs (pointed at 127.0.0.1)");
    check(!spotter.addDecode(replay, QStringLiteral("FT8")) && spotter.pendingCount() == 0, "PSK Reporter: a replayed decode is not queued");
    check(!spotter.addDecode(sim, QStringLiteral("FT8")) && spotter.pendingCount() == 0, "PSK Reporter: a simulated decode is not queued");
    check(spotter.addDecode(live, QStringLiteral("FT8")) && spotter.pendingCount() == 1, "...and the same decode, live, is (the control)");
    spotter.stop();

    // UDP Decode.
    Peer peer;
    Ft8UdpServer udp;
    udp.setConfig(networkFor(peer));
    udp.start();
    waitFor([&] { return peer.count(0) >= 1; });
    udp.postDecode(sim);
    settle();
    check(peer.count(2) == 0, "UDP: a simulated decode is not announced");
    udp.postDecode(replay);
    check(waitFor([&] { return peer.count(2) == 1; }), "UDP: a replayed decode is announced...");
    Ft8Udp::DecodeFields f = Ft8UdpServer::fieldsFor(replay);
    f.isNew = false;
    f.offAir = true;
    check(peer.got.last() == Ft8Udp::decode(QStringLiteral("AetherSDR-FT8"), 2, f), "...as an old, off-air decode, byte for byte");
    udp.postDecode(live);
    check(waitFor([&] { return peer.count(2) == 2; }) && peer.got.last() == Ft8Udp::decode(QStringLiteral("AetherSDR-FT8"), 2, Ft8UdpServer::fieldsFor(live)),
          "UDP: a live decode is announced as new (the control)");
    udp.stop();
}

// The dialog is built from these calls; they are pinned in its source, because a window cannot be built in a
// unit test here.
void dialogUsesThePolicy()
{
    QFile f(QStringLiteral(AETHER_SOURCE_DIR "/src/gui/Ft8PocDialog.cpp"));
    check(f.open(QIODevice::ReadOnly), "(the dialog's source is readable)");
    const QString src = QString::fromUtf8(f.readAll());
    const qsizetype note = src.indexOf(QLatin1String("void Ft8PocDialog::noteDecode"));
    check(note > 0 && src.mid(note, 400).contains(QLatin1String("if (!d.toMap()) return;")),
          "the dialog's noteDecode (map stations and waterfall labels) asks Ft8PocDecode::toMap()");
    const qsizetype dec = src.indexOf(QLatin1String("void Ft8PocDialog::onDecoded"));
    const QString body = src.mid(dec, 5000);
    check(body.contains(QLatin1String("m_model->saveDecode(d);")) && body.contains(QLatin1String("m_psk->addDecode(d, d.mode);"))
              && body.contains(QLatin1String("m_udp->postDecode(d);")) && body.contains(QLatin1String("if (!d.replayed) m_qsoPanel->onDecode")),
          "onDecoded sends every decode through the guarded sinks, and a replayed one never to the sequencer");
}

// `get ft8 config`: the effective settings, never a secret.
void configSnapshotHasNoSecrets()
{
    Ft8PocConfig cfg;
    cfg.station.myCall = QStringLiteral("K5PTB");
    cfg.logging.cloudlog = true;
    cfg.logging.cloudlogUrl = QStringLiteral("https://op:hunter2@cloud.example/index.php?key=TOPSECRET#frag");
    cfg.logging.eqsl = true;
    cfg.logging.eqslUser = QStringLiteral("K5PTB");
    const QJsonObject c = Ft8AutomationArgs::configSnapshot(cfg, true, false);
    const QString dump = QString::fromUtf8(QJsonDocument(c).toJson());
    std::printf("      config keys: %s\n", qPrintable(c.keys().join(QLatin1Char(' '))));
    check(!dump.contains(QLatin1String("hunter2")) && !dump.contains(QLatin1String("TOPSECRET")) && dump.contains(QLatin1String("cloud.example")),
          "config: the API URL keeps its host and loses its credentials and query");
    const QJsonObject secrets = c.value(QStringLiteral("secrets")).toObject();
    check(secrets.value(QStringLiteral("cloudlogApiKey")).toString() == QLatin1String("set")
              && secrets.value(QStringLiteral("eqslPassword")).toString() == QLatin1String("not set"),
          "config: the keychain items read \"set\" or \"not set\"");
    check(dump.contains(QLatin1String("K5PTB")) && c.contains(QStringLiteral("station")), "config: the settings are there");
    const QJsonObject red = Ft8AutomationArgs::redactSecrets(QJsonObject{
        {QStringLiteral("eqslPassword"), QStringLiteral("p1")},
        {QStringLiteral("nested"), QJsonObject{{QStringLiteral("api_key"), QStringLiteral("p2")}, {QStringLiteral("fine"), 1}}},
        {QStringLiteral("list"), QJsonArray{QJsonObject{{QStringLiteral("authToken"), QStringLiteral("p3")}}}}});
    const QString rd = QString::fromUtf8(QJsonDocument(red).toJson());
    check(!rd.contains(QLatin1String("p1")) && !rd.contains(QLatin1String("p2")) && !rd.contains(QLatin1String("p3"))
              && red.value(QStringLiteral("nested")).toObject().value(QStringLiteral("fine")).toInt() == 1,
          "a value under a key that names a password, key or token is withheld, wherever it nests");
}

// ---- the model: replay, inject ---------------------------------------------------------------------------

struct Rig {
    RadioModel radio;
    Ft8Jt9PocModel model{radio};
    QTemporaryDir dir;
    QList<Ft8PocDecode> decodes;
    Ft8PocConfig cfg;
    explicit Rig(const QString& jt9)
    {
        cfg.station.myCall = QStringLiteral("K5PTB");
        cfg.station.myGrid = QStringLiteral("EM10");
        cfg.decoder.jt9Path = jt9;
        cfg.saving.allTxtDir = dir.filePath(QStringLiteral("txt"));
        cfg.saving.saveDir = dir.filePath(QStringLiteral("wav"));
        cfg.saving.wav = Ft8PocConfig::Saving::Wav::None;
        cfg.saving.allTxt = Ft8PocConfig::Saving::AllTxt::NoSplit;
        cfg.saving.removeOld = false;
        model.setConfig(cfg);
        QObject::connect(&model, &Ft8Jt9PocModel::decoded, [this](const Ft8PocDecode& d) { decodes.append(d); });
    }
    QString allTxt() const { return readAll(QDir(Ft8Saver::allTxtDir(cfg.saving)).filePath(QStringLiteral("ALL.TXT"))); }
};

// RFC #8044 condition 4: each decoder is its own. A second model in the process (a second AetherSDR window's worth)
// never stops the first's jt9: with one fixed shared-memory key, the second start told the first's jt9 to quit. Each
// jt9 needs a 48 MB block, and macOS allows 100 MB in all (WSJT-X's installer settings), so a second decoder runs
// only where there is room (not while another AetherSDR or WSJT-X is decoding); without room it is refused, and the
// first must still run. A decoder stopped and started again at once starts, after its last jt9 has gone.
void twoDecodersApart(const QString& jt9)
{
    Rig a(jt9);
    Rig b(jt9);
    check(a.model.start(), "decoders: the first starts");
    settle(1000);
    check(a.model.isRunning(), "decoders: (the first is running)");
    QStringList refused;
    QObject::connect(&b.model, &Ft8Jt9PocModel::statusChanged, [&](const QString& t) { refused << t; });
    b.model.start();
    settle(1500);
    check(a.model.isRunning(), "decoders: a second decoder starting never stops the first");
    const bool both = b.model.isRunning();
    if (both) {
        check(a.model.outputDir() != b.model.outputDir(), "decoders: each has its own run folder");
        const QStringList slot{QStringLiteral(AETHER_SOURCE_DIR "/tests/fixtures/ft8_replay/261210_120000.wav")};
        QSignalSpy aDone(&a.model, &Ft8Jt9PocModel::replayFinished);
        QSignalSpy bDone(&b.model, &Ft8Jt9PocModel::replayFinished);
        QString why;
        check(a.model.startReplay(slot, &why) && b.model.startReplay(slot, &why), "decoders: both replay a slot");
        check(waitFor([&] { return aDone.count() == 1 && bDone.count() == 1; }, 120000), "decoders: both replays finish");
        std::printf("      decoders: %d and %d decodes\n", int(a.decodes.size()), int(b.decodes.size()));
        check(!a.decodes.isEmpty() && a.decodes.size() == b.decodes.size(), "decoders: each decodes the slot, the same decodes");
    } else {
        // Only the system's shared-memory limit may refuse it, never a name the first one holds.
        check(!refused.join(QLatin1Char(' ')).contains(QLatin1String("already exists")), "decoders: the second has its own memory");
        std::printf("      decoders: no room for a second 48 MB block here (another decoder is running): the side-by-side "
                    "replay was not run\n");
    }
    b.model.stop();
    const int before = int(a.decodes.size());
    a.model.stop();
    check(a.model.start(), "decoders: one stopped and started again at once starts");
    check(waitFor([&] { return a.model.isRunning(); }, 5000), "decoders: ...and runs, once its last jt9 has gone");
    const QStringList again{QStringLiteral(AETHER_SOURCE_DIR "/tests/fixtures/ft8_replay/261210_120000.wav")};
    QSignalSpy done(&a.model, &Ft8Jt9PocModel::replayFinished);
    QString why;
    check(a.model.startReplay(again, &why), "decoders: the restarted decoder replays a slot");
    check(waitFor([&] { return done.count() == 1; }, 120000) && int(a.decodes.size()) > before,
          "decoders: ...and decodes it");
    a.model.stop();
}

// What the dialog does with a decode, sink by sink, without a window.
void sinkLikeTheDialog(Rig& rig, Ft8PskReporterSpotter& psk, Ft8UdpServer& udp, const Ft8PocDecode& d)
{
    rig.model.saveDecode(d);
    psk.addDecode(d, d.mode);
    udp.postDecode(d);
}

void replayThroughTheModel(const QString& jt9)
{
    Rig rig(jt9);
    Peer peer;
    Ft8UdpServer udp;
    udp.setConfig(networkFor(peer));
    udp.start();
    Ft8PskReporterSpotter psk;
    psk.setConfig(pskAtLocalhost());
    psk.setLocalStation(QStringLiteral("K5PTB"), QStringLiteral("EM10"), QString(), QString());
    psk.start();
    QObject::connect(&rig.model, &Ft8Jt9PocModel::decoded,
                     [&](const Ft8PocDecode& d) { sinkLikeTheDialog(rig, psk, udp, d); });

    QString why;
    check(!rig.model.startReplay({}, &why), "replay: nothing to replay is refused");
    check(!rig.model.startReplay({QStringLiteral(AETHER_SOURCE_DIR "/tests/fixtures/ft8_replay/261210_120000.wav")}, &why)
              && why.contains(QLatin1String("not running")),
          "replay: refused while the model is not running (Start first)");
    if (!rig.model.start()) {
        std::printf("SKIP: the model did not start (shared memory or jt9 unavailable): %s\n", qPrintable(why));
        g_skippedWsjtx = true;
        return;
    }
    QSignalSpy changed(&rig.model, &Ft8Jt9PocModel::replayChanged);
    QSignalSpy finished(&rig.model, &Ft8Jt9PocModel::replayFinished);
    QSignalSpy levels(&rig.model, &Ft8Jt9PocModel::inputLevel);   // the input meter reads replayed audio too
    QSignalSpy passes(&rig.model, &Ft8Jt9PocModel::stageFinished);
    const QString dirPath = QStringLiteral(AETHER_SOURCE_DIR "/tests/fixtures/ft8_replay");
    const QStringList files = Ft8Replay::filesFor(dirPath, true, &why);
    check(files.size() == 2, "the two committed fixtures are found");
    check(rig.model.startReplay(files, &why), "replay starts");
    check(rig.model.isReplaying() && rig.model.replayText().startsWith(QLatin1String("Replay")), "isReplaying, and the clock text says Replay");
    check(!rig.model.startReplay(files, &why) && why.contains(QLatin1String("already")), "a second replay is refused while one runs");
    Ft8Jt9PocModel::Injection inj;
    inj.message = QStringLiteral("CQ K1ABC FN42");
    check(!rig.model.injectDecode(inj, &why) && why.contains(QLatin1String("replaying")), "...and an injection is too");
    check(waitFor([&] { return finished.count() == 1; }, 180000), "the replay finishes");

    {
        // One reading per 3456 samples ingested: the FT8 file is 15 s (52 full blocks), the FT4 one 7.5 s (26 of 3456 samples).
        bool sane = true;
        for (const QList<QVariant>& l : levels)
            sane = sane && l.at(0).toFloat() >= 0.0f && l.at(1).toFloat() >= l.at(0).toFloat() - 0.01f;
        std::printf("      %d input level readings from the replay\n", int(levels.count()));
        check(levels.count() == 52 + 26 && sane,
              "the model emits inputLevel once per 3456 samples of replayed audio");
    }
    check(!rig.model.isReplaying() && changed.count() >= 2 && !changed.last().first().toBool(), "replayChanged(false) at the end");
    std::printf("      %d decode passes for 2 replayed slots\n", int(passes.count()));
    check(passes.count() == 2, "a replayed slot is one disk-data decode request at its end, as WSJT-X's File > Open (jt9 runs the passes)");
    check(rig.model.mode() == Ft8Mode::Ft8, "the model's mode is back to the configured one");
    const auto wanted = [&](const char* msg, int hz, int slotUtc) {
        for (const Ft8PocDecode& d : rig.decodes)
            if (d.message == QLatin1String(msg) && std::abs(d.hz - hz) <= 3 && d.slotUtc == slotUtc && d.replayed && !d.simulated) return true;
        return false;
    };
    check(wanted("CQ K1ABC FN42", 1000, 120000), "FT8: the message comes back at its offset, stamped from the file name, flagged replayed");
    check(wanted("CQ W1AW FN31", 1500, 120008), "FT4: the message comes back (mode from the sample count), stamped :08");
    const bool allReplayed = std::all_of(rig.decodes.cbegin(), rig.decodes.cend(), [](const Ft8PocDecode& d) { return d.replayed; });
    check(!rig.decodes.isEmpty() && allReplayed, "every decode of the replay is flagged replayed");
    for (const Ft8PocDecode& d : rig.decodes)
        if (d.message.startsWith(QLatin1String("CQ K1ABC"))) check(d.snr >= -2 && d.snr <= 14, "the SNR is about what the fixture was made with");

    settle(500);   // the writer thread
    const QString all = rig.allTxt();
    check(all.contains(QLatin1String("261210_120000")) && all.contains(QRegularExpression(QStringLiteral("261210_120000 +0\\.000 Rx FT8 .*CQ K1ABC FN42"))),
          "ALL.TXT has the FT8 line with the file's time stamp");
    check(all.contains(QRegularExpression(QStringLiteral("261210_120008 +0\\.000 Rx FT4 .*CQ W1AW FN31"))), "...and the FT4 line, stamped :08 as the file is named");
    check(psk.pendingCount() == 0, "PSK Reporter received nothing from the replay");
    check(waitFor([&] { return peer.count(2) >= 2; }), "the replayed decodes reached UDP");
    Ft8Udp::DecodeFields f = Ft8UdpServer::fieldsFor(rig.decodes.first());
    check(peer.count(2) == int(rig.decodes.size()), "...one Decode each");
    bool oldOffAir = true;
    for (const QByteArray& d : peer.got) {
        QDataStream ds(d);
        quint32 m, s, t;
        ds >> m >> s >> t;
        if (t != 2) continue;
        QByteArray id;
        bool isNew = true;
        ds >> id >> isNew;
        oldOffAir = oldOffAir && !isNew;
    }
    check(oldOffAir, "...each marked not new (WSJT-X's own client reads only that flag)");
    (void)f;

    const QVector<Ft8SlotRecord> recs = rig.model.slotRecords();
    check(recs.size() == 2 && recs[0].replayed && recs[0].decoded && recs[0].mode == QLatin1String("FT8") && recs[1].mode == QLatin1String("FT4")
              && recs[0].decodes >= 1 && recs[1].decodes >= 1 && !recs[0].stages.isEmpty() && recs[0].slotUtc == 120000,
          "slotRecords: both slots, decoded, with their stages and decode counts");
    check(rig.model.config().decoder.mode == QLatin1String("FT8"), "the settings were not touched by the FT4 file");

    // The same message injected through the same sinks reaches none of them.
    const QString before = rig.allTxt();
    Ft8Jt9PocModel::Injection sim;
    sim.message = QStringLiteral("CQ K1ABC FN42");
    check(rig.model.injectDecode(sim, &why), "inject: accepted");
    settle(500);
    check(rig.allTxt() == before, "inject: ALL.TXT is unchanged");
    check(psk.pendingCount() == 0, "inject: PSK Reporter queue is empty");
    check(peer.count(2) == int(rig.decodes.size()) - 1, "inject: no UDP Decode was sent for it");
    rig.model.stop();
}

void injectDrivesTheSequencer()
{
    struct Port : Ft8QsoPort {
        bool enabled = false;
        bool enableTx() override { enabled = true; return true; }
        void disableTx() override { enabled = false; }
        void halt() override { enabled = false; }
        bool tune(bool) override { return false; }
        bool enableTx(const std::shared_ptr<TxController>&) override { return enableTx(); }
        bool tune(bool, const std::shared_ptr<TxController>&) override { return false; }
        void noteOperatorAction() override {}
        bool isEnabled() const override { return enabled; }
        bool isTransmitting() const override { return false; }
        bool isTuning() const override { return false; }
        int watchdogMinutesLeft() const override { return 5; }
    };
    RadioModel radio;
    Ft8Jt9PocModel model(radio);
    Ft8PocConfig cfg;
    cfg.station.myCall = QStringLiteral("K5PTB");
    cfg.station.myGrid = QStringLiteral("EM10");
    cfg.transmit.autoSeq = true;
    model.setConfig(cfg);
    Ft8QsoPanel panel;
    Port port;
    panel.setConfig(cfg, cfg.station.myCall, cfg.station.myGrid);
    panel.setPort(&port);
    QList<Ft8PocDecode> seen;
    QObject::connect(&model, &Ft8Jt9PocModel::decoded, [&](const Ft8PocDecode& d) {
        seen.append(d);
        Ft8SeqDecode sd;   // as the dialog's seqDecode()
        sd.message = d.message;
        sd.snr = d.snr;
        sd.dt = d.dt;
        sd.hz = d.hz;
        sd.slotSeconds = (d.slotStartMs / 1000) % 86400;
        panel.onDecode(sd);
    });

    // The operator is calling CQ with Enable Tx on; a simulated station answers.
    panel.onEnabledChanged(true);
    port.enabled = true;
    QString why;
    Ft8Jt9PocModel::Injection inj;
    inj.message = QStringLiteral("k5ptb  w1aw fn31");
    inj.snr = -8;
    check(!model.injectDecode({QString()}, &why) && !model.injectDecode({QString(37 + 1, QLatin1Char('A'))}, &why)
              && !model.injectDecode({QStringLiteral("CQ \xc3\xa9")}, &why),
          "inject: an empty, an over-long and a non-ASCII message are refused");
    check(model.injectDecode(inj, &why) && seen.size() == 1, "inject: the decode is delivered at once for this slot");
    const Ft8PocDecode d = seen.value(0);
    Ft8ModeInfo::Line parsed;
    check(d.simulated && !d.replayed && d.message == QLatin1String("K5PTB W1AW FN31") && d.snr == -8 && d.hz == cfg.decoder.rxOffsetHz
              && d.stage == 0 && Ft8ModeInfo::parseLine(d.raw, &parsed) && parsed.message == d.message && parsed.hz == d.hz && parsed.snr == -8,
          "the decode is simulated, upper-cased, at the Rx offset, with a raw line jt9 would have printed");
    check(d.slotStartMs == Ft8ModeInfo::slotStart(QDateTime::currentMSecsSinceEpoch(), Ft8Mode::Ft8)
              || d.slotStartMs == Ft8ModeInfo::slotStart(QDateTime::currentMSecsSinceEpoch(), Ft8Mode::Ft8) - 15000,
          "...in the slot in progress");
    check(panel.sequencer().dxCall() == QLatin1String("W1AW") && panel.sequencer().ntx() == 2
              && panel.nextMessage().startsWith(QLatin1String("W1AW K5PTB ")),
          "the sequencer answers the CQ reply: DX W1AW, Tx2 (the report) is next");
    QSignalSpy later(&model, &Ft8Jt9PocModel::decoded);
    inj.nextSlot = true;
    check(model.injectDecode(inj, &why) && later.count() == 0, "inject --slot next: accepted, and not delivered now");
}

// ---- worked-before from our own log ------------------------------------------------------------------------

Ft8LogQso logged(const char* call, const char* grid, int minute)
{
    Ft8LogQso q;
    q.call = QString::fromLatin1(call);
    q.grid = QString::fromLatin1(grid);
    q.mode = QStringLiteral("FT8");
    q.rptSent = QStringLiteral("-05");
    q.rptRcvd = QStringLiteral("-10");
    q.on = QDateTime(QDate(2026, 12, 10), QTime(15, minute, 0), QTimeZone::UTC);
    q.off = q.on.addSecs(45);
    q.band = QStringLiteral("20m");
    q.dialHz = 14075500;
    q.myCall = QStringLiteral("K5PTB");
    q.myGrid = QStringLiteral("EM10");
    return q;
}

// WSJT-X reads its own wsjtx_log.adi at startup (WorkedBefore.cpp); so does the tool, into the provider the
// highlighting reads, next to whatever ADIF the app imports.
void workedFromOwnLog()
{
    QTemporaryDir dir;
    QFile cty(dir.filePath(QStringLiteral("cty.dat")));
    cty.open(QIODevice::WriteOnly);
    cty.write("United States:           05:  08:  NA:   37.53:    91.67:     5.0:  K:\n    K,W,N;\n");
    cty.close();
    const QString log = Ft8Log::logFilePath(dir.path());
    QString why;
    check(Ft8Log::appendToLog(log, Ft8Log::qsoToAdif(logged("K1ABC", "FN42", 10)), QDateTime::currentDateTimeUtc(), QStringLiteral("t"), &why)
              && Ft8Log::appendToLog(log, Ft8Log::qsoToAdif(logged("K5XYZ", "EM12", 20)), QDateTime::currentDateTimeUtc(), QStringLiteral("t"), &why),
          "two QSOs are logged to wsjtx_log.adi");
    {
        DxccColorProvider p;
        p.loadCtyDat(cty.fileName());
        p.enableWorkedBefore();
        check(!p.workedBefore().callWorked(QStringLiteral("K1ABC"), QStringLiteral("20m"), QStringLiteral("DATA")), "a fresh provider: not worked");
        check(p.loadOwnLog(log) == 2, "loadOwnLog reads both");
        check(p.workedBefore().callWorked(QStringLiteral("K1ABC"), QStringLiteral("20m"), QStringLiteral("DATA"))
                  && p.workedBefore().gridWorked(QStringLiteral("FN42"), QStringLiteral("20m"), QStringLiteral("DATA"))
                  && !p.workedBefore().callWorked(QStringLiteral("K1ABC"), QStringLiteral("40m"), QStringLiteral("DATA")),
              "the call and grid are worked on that band and not another");
        check(p.loadOwnLog(log) == 0 && p.qsoCount() == 2, "reading the file again counts nothing twice");
    }
    // Recreated (the program restarted): the log still colors.
    DxccColorProvider p2;
    p2.loadCtyDat(cty.fileName());
    p2.enableWorkedBefore();
    check(p2.loadOwnLog(log) == 2 && p2.workedBefore().callWorked(QStringLiteral("K5XYZ"), QString(), QString()),
          "a recreated provider reads the log back: the call is worked");

    // The app's own ADIF import: a QSO in both files counts once, and the import does not wipe ours.
    const QString main = dir.filePath(QStringLiteral("main.adi"));
    {
        QFile f(main);
        f.open(QIODevice::WriteOnly);
        f.write("<adif_ver:5>3.1.0 <eoh>\n" + Ft8Log::qsoToAdif(logged("K1ABC", "FN42", 10)) + " <eor>\n"
                + Ft8Log::qsoToAdif(logged("W1AW", "FN31", 30)) + " <eor>\n");
    }
    QSignalSpy imported(&p2, &DxccColorProvider::importFinished);
    p2.importAdifFile(main);
    check(waitFor([&] { return imported.count() >= 1; }, 5000), "the import finishes");
    check(p2.qsoCount() == 3, "K1ABC (in both files), W1AW and K5XYZ: three QSOs, the shared one once");
    check(p2.workedBefore().callWorked(QStringLiteral("K5XYZ"), QStringLiteral("20m"), QStringLiteral("DATA"))
              && p2.workedBefore().callWorked(QStringLiteral("W1AW"), QStringLiteral("20m"), QStringLiteral("DATA")),
          "the import kept our own QSO and added its own");
    p2.addQso([] { QsoRecord r; r.callsign = QStringLiteral("K1ABC"); r.band = QStringLiteral("20m"); r.modeGroup = QStringLiteral("DATA");
                   r.qsoDate = QDate(2026, 12, 10); return r; }());
    check(p2.qsoCount() == 3, "a QSO logged again by the tool that the log already has counts once");
}


// The multithreaded decoder needs a jt9 from WSJT-X 3.0.2: below that, or unknown, a stored "on" is kept in
// the config but the model does not act on it.
// RFC #8044 condition 1: a jt9 from any release but WSJT-X 3.0.0, 3.0.1 or 3.0.2, or of a release that cannot be read,
// is refused at start, with a message naming its release and the supported ones, and is never launched. (The "jt9"
// here is a script that does nothing, its release fixed by the cache: were the gate to fail, launching it is harmless.)
void versionGate()
{
    using V = Ft8Jt9Version;
    QTemporaryDir dir;
#ifdef Q_OS_WIN
    const QString exe = dir.filePath(QStringLiteral("fake-jt9.bat"));
    const QByteArray body = "@exit /b 0\r\n";
#else
    const QString exe = dir.filePath(QStringLiteral("fake-jt9"));
    const QByteArray body = "#!/bin/sh\nexit 0\n";
#endif
    {
        QFile f(exe);
        check(f.open(QIODevice::WriteOnly) && f.write(body) == body.size(), "(version gate: the stand-in jt9 is written)");
        f.close();
        f.setPermissions(f.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeUser);
    }
    check(QFileInfo(exe).isExecutable(), "(version gate: the stand-in jt9 is executable)");
    struct Case {
        V version;
        const char* says;
    };
    for (const Case& c : {Case{{2, 7, 0}, "WSJT-X 2.7.0"}, Case{{3, 3, 0}, "WSJT-X 3.3.0"}, Case{{3, 0, 3}, "WSJT-X 3.0.3"},
                          Case{{}, "could not be read"}}) {
        V::setCachedForTest(exe, c.version);
        RadioModel radio;
        Ft8Jt9PocModel model(radio);
        Ft8PocConfig cfg;
        cfg.decoder.jt9Path = exe;
        model.setConfig(cfg);
        QStringList said;
        QObject::connect(&model, &Ft8Jt9PocModel::statusChanged, [&said](const QString& t) { said << t; });
        const bool started = model.start();
        const QString text = said.join(QLatin1Char('\n'));
        check(!started && !model.isRunning() && text.contains(QLatin1String(c.says))
                  && text.contains(QLatin1String("supports WSJT-X 3.0.0, 3.0.1 and 3.0.2"))
                  && text.contains(QLatin1String("official package")),
              qPrintable(QStringLiteral("version gate: %1 is refused, saying so").arg(QLatin1String(c.says))));
    }
    V::clearCache();
}

void multithreadGate()
{
    using V = Ft8Jt9Version;
    RadioModel radio;
    Ft8Jt9PocModel model(radio);
    Ft8PocConfig cfg;
    cfg.decoder.multithread.enabled = true;
    cfg.decoder.multithread.threads = 4;

    cfg.decoder.jt9Path = QStringLiteral("/fake/jt9-300");
    V::setCachedForTest(cfg.decoder.jt9Path, {3, 0, 0});
    model.setConfig(cfg);
    check(!model.effectiveMultithread().enabled, "jt9 3.0.0 does not apply a stored multithreaded \"on\"");
    check(model.config().decoder.multithread.enabled && model.config().decoder.multithread.threads == 4,
          "the stored \"on\" is not overwritten");
    check(model.stageSeconds().size() == 3, "the standard three-stage schedule on 3.0.0");

    cfg.decoder.jt9Path = QStringLiteral("/fake/jt9-unknown");
    V::setCachedForTest(cfg.decoder.jt9Path, {});
    model.setConfig(cfg);
    check(!model.effectiveMultithread().enabled, "an unknown jt9 version does not apply it either");

    cfg.decoder.jt9Path = QStringLiteral("/fake/jt9-302");
    V::setCachedForTest(cfg.decoder.jt9Path, {3, 0, 2});
    model.setConfig(cfg);
    check(model.effectiveMultithread().enabled && model.effectiveMultithread().threads == 4, "jt9 3.0.2 applies it");
    check(model.stageSeconds().size() == 1, "the one-stage multithreaded schedule (Normal start) on 3.0.2");

    cfg.decoder.multithread.enabled = false;
    model.setConfig(cfg);
    check(!model.effectiveMultithread().enabled, "off stays off on 3.0.2");
}

} // namespace

// Decode parity on real signals (E2E-TEST-PLAN 1.1): two busy off-air 20 m slots (Paul, 2026-05-30), replayed through the
// model, must give exactly what WSJT-X's jt9 gives run on the same files: every message, SNR, DT and frequency. A
// replayed file is one disk-data decode (WSJT-X File > Open; jt9 runs the FT8 passes itself). Sent pass by pass without
// that flag, jt9's wall-clock bail-out dropped about 6% of the decodes and moved SNRs.
void offAirParity(const QString& jt9)
{
    const QString dirPath = QStringLiteral(AETHER_SOURCE_DIR "/tests/fixtures/ft8_offair");
    QString why;
    const QStringList files = Ft8Replay::filesFor(dirPath, true, &why);
    check(files.size() == 2, "parity: the two off-air slots are found");
    if (files.size() != 2) return;

    // jt9 directly, both files in one process (it keeps its hash table across them, as the window's jt9 does).
    QTemporaryDir work;
    QProcess p;
    p.setWorkingDirectory(work.path());
    QStringList args{QStringLiteral("-8"), QStringLiteral("-d"), QStringLiteral("3"), QStringLiteral("-L"), QStringLiteral("100"),
                     QStringLiteral("-H"), QStringLiteral("3100"), QStringLiteral("-f"), QStringLiteral("1500"), QStringLiteral("-F"),
                     QStringLiteral("20"), QStringLiteral("-c"), QStringLiteral("K5PTB"), QStringLiteral("-G"), QStringLiteral("EM10")};
    args << files;
    p.start(jt9, args);
    check(p.waitForFinished(120000), "parity: jt9 ran on the files");
    QMap<QString, QString> direct;   // "utc message" -> "snr dt hz"
    static const QRegularExpression line(QStringLiteral("^(\\d{6})\\s+(-?\\d+)\\s+(-?\\d+\\.\\d)\\s+(\\d+)\\s+~\\s+(.*?)\\s*(?:a\\d)?\\s*$"));
    for (const QString& l : QString::fromLocal8Bit(p.readAllStandardOutput()).split(QLatin1Char('\n'))) {
        const QRegularExpressionMatch m = line.match(l.trimmed());
        if (!m.hasMatch()) continue;
        const QString msg = m.captured(5).simplified();
        const double dt = m.captured(3).toDouble() + 0.0;   // "-0.0" and "0.0" are one DT
        direct.insert(m.captured(1) + QLatin1Char(' ') + msg,
                      QStringLiteral("%1 %2 %3").arg(m.captured(2).toInt()).arg(QString::number(dt == 0.0 ? 0.0 : dt, 'f', 1))
                          .arg(m.captured(4).toInt()));
    }

    // The window's path.
    Rig rig(jt9);
    rig.cfg.decoder.depth = 3;
    rig.cfg.decoder.enableAp = true;   // jt9's file mode always has AP on
    rig.model.setConfig(rig.cfg);
    if (!rig.model.start()) {
        std::printf("SKIP: the model did not start for the parity check\n");
        g_skippedWsjtx = true;
        return;
    }
    QSignalSpy finished(&rig.model, &Ft8Jt9PocModel::replayFinished);
    check(rig.model.startReplay(files, &why), "parity: the replay starts");
    check(waitFor([&] { return finished.count() == 1; }, 180000), "parity: the replay finishes");
    rig.model.stop();
    QMap<QString, QString> ours;
    for (const Ft8PocDecode& d : rig.decodes)
        ours.insert(QStringLiteral("%1 %2").arg(d.slotUtc, 6, 10, QLatin1Char('0')).arg(d.message.simplified()),
                    QStringLiteral("%1 %2 %3").arg(d.snr).arg(QString::number(std::abs(d.dt) < 0.05 ? 0.0 : d.dt, 'f', 1)).arg(d.hz));
    QStringList diff;
    for (auto it = direct.cbegin(); it != direct.cend(); ++it)
        if (ours.value(it.key()) != it.value()) diff << QStringLiteral("jt9 %1 [%2] ours [%3]").arg(it.key(), it.value(), ours.value(it.key()));
    for (auto it = ours.cbegin(); it != ours.cend(); ++it)
        if (!direct.contains(it.key())) diff << QStringLiteral("only ours %1 [%2]").arg(it.key(), it.value());
    std::printf("      parity: jt9 %d decodes, ours %d, %d difference(s)\n", int(direct.size()), int(ours.size()), int(diff.size()));
    for (int i = 0; i < std::min<int>(diff.size(), 10); ++i) std::printf("        %s\n", qPrintable(diff[i]));
    check(direct.size() >= 90 && diff.isEmpty(),
          "parity: the window's decodes of two off-air slots equal jt9's, message, SNR, DT and frequency");
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    const QString realHome = QString::fromLocal8Bit(qgetenv("HOME"));   // the profile below redirects it
    TestSettingsProfile settings(QStringLiteral("ft8-automation-test"));
    QApplication app(argc, argv);
    const QString toolDir = realHome + QStringLiteral("/wsjtx/build-jt9");
    if (argc == 3 && QLatin1String(argv[1]) == QLatin1String("--write-fixtures")) {
        const bool ok = writeFixture(kFt8Fixture, QString::fromLocal8Bit(argv[2]), toolDir)
                        && writeFixture(kFt4Fixture, QString::fromLocal8Bit(argv[2]), toolDir);
        std::printf("%s\n", ok ? "fixtures written" : "FAILED");
        return ok ? 0 : 1;
    }
    argumentText();
    replayFiles();
    decodeSinks();
    dialogUsesThePolicy();
    configSnapshotHasNoSecrets();
    injectDrivesTheSequencer();
    workedFromOwnLog();
    versionGate();
    multithreadGate();
    // The jt9 for the replay half: the WSJT-X 3.0.2 reference build when there is one (the Mac's), else an
    // installed WSJT-X found where the window looks (/usr/bin, C:\WSJT\wsjtx\bin, ...), but only a 3.0.2: the
    // off-air fixtures were decoded by 3.0.2, so another release could differ for its own reasons.
    QString jt9;
    if (QFileInfo(toolDir + QStringLiteral("/jt9")).isExecutable()) {
        jt9 = toolDir + QStringLiteral("/jt9");
    } else {
        for (const QString& c : ft8DefaultJt9Candidates()) {
            if (QFileInfo(c).isFile() && QFileInfo(c).isExecutable() && Ft8Jt9Version::detect(c) == Ft8Jt9Version{3, 0, 2}) {
                jt9 = c;
                break;
            }
        }
    }
    if (!jt9.isEmpty()) {
        std::printf("      replay half: jt9 %s\n", qPrintable(QDir::toNativeSeparators(jt9)));
        replayThroughTheModel(jt9);
        twoDecodersApart(jt9);
        offAirParity(jt9);
    } else {
        std::printf("SKIP: no WSJT-X 3.0.2 jt9 in %s or an install location: the replay half did not run\n",
                    qPrintable(toolDir));
        g_skippedWsjtx = true;
    }
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : (g_skippedWsjtx ? 77 : 0);
}
