// X6200Backend (family "x6200", M1 view + M2 control) against two in-process fake radios:
// a Panel and a TCI QWebSocketServer on 127.0.0.1 and ephemeral ports. Nothing
// leaves the machine. Pins:
//  - connected() once, after the Panel's hello AND first state, then the Icom order
//    (capabilities, pan, slice);
//  - state -> slice frequency/mode/filter, pan centre/width, deltas only, a new
//    boot as a full refresh;
//  - spectrum -> 1024 dBm floats (skipped while the radio transmits), S-meter,
//    RX audio as 24 kHz stereo on both publish paths;
//  - control: a setter sends exactly one TCI request (coalesced to one per 50 ms),
//    the model moves only when the Panel's state says so, an unconfirmed request is
//    snapped back after the settle time and never before, a locked radio or an
//    out-of-range dial sends nothing; setKeying sends nothing and `trx` never goes out;
//  - disconnectRadio(): disconnected() exactly once, nothing after it.
#include "TxTestAuthority.h"
#include "core/backends/xiegu/OpenX6Protocol.h"
#include "core/backends/xiegu/X6200Backend.h"
#include "core/backends/xiegu/X6200Credentials.h"
#include "core/backends/xiegu/X6200PanelLink.h"
#include "core/backends/xiegu/X6200TciLink.h"
#include "gui/PanSpanControlGate.h"

#include <QHostAddress>
#include <QRegularExpression>
#include <QElapsedTimer>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QWebSocket>
#include <QWebSocketServer>
#include <QtEndian>
#include <QtTest>

#include <cmath>
#include <limits>
#include <cstring>

using namespace AetherSDR;
using namespace AetherSDR::xiegu;

namespace {

const QByteArray kState =
    "{\"freq\":7074000,\"mode\":3,\"flo\":100,\"fhi\":2900,\"kt\":700,\"agc\":3,\"pre\":0,\"att\":0,\"nb\":0,\"nr\":0,"
    "\"sql\":0,\"rfg\":63,\"vol\":0,\"pwr\":5.0,\"step\":500,\"zoom\":4,\"vfo\":0,\"atu\":1,\"bat\":-1,\"tx\":0,"
    "\"lock\":1,\"tune\":0,\"tune_s\":15,\"ulock\":0,\"cwrise\":1,\"app\":\"FT8\"}";

// A raw spectrum frame as the modified firmware sends it (0xFFFC, src/remote_psd.h there).
QByteArray rawSpectrum(quint16 n, quint32 centre, quint32 span, quint8 kind, quint8 flags, qint16 tenths,
                       quint32 sameSeqAs = 0, int peakBin = -1, qint16 peakTenths = 0)
{
    static quint32 seq = 0;                // every frame a new one, as the radio's are, unless asked
    QByteArray b(20 + 2 * n, '\0');
    auto* p = reinterpret_cast<uchar*>(b.data());
    qToLittleEndian<quint16>(0xFFFC, p);
    qToLittleEndian<quint16>(n, p + 2);
    qToLittleEndian<quint32>(centre, p + 4);
    qToLittleEndian<quint32>(span, p + 8);
    qToLittleEndian<quint32>(sameSeqAs != 0 ? sameSeqAs : ++seq, p + 12);
    p[16] = kind;
    p[17] = flags;
    p[18] = 4;
    for (int i = 0; i < n; ++i) { qToLittleEndian<qint16>(i == peakBin ? peakTenths : tenths, p + 20 + 2 * i); }
    return b;
}

QByteArray spectrumFrame(int n)
{
    QByteArray b(16 + n, '\0');
    const quint16 mark = qToLittleEndian<quint16>(0xFFFF);
    const quint16 nn = qToLittleEndian<quint16>(static_cast<quint16>(n));
    std::memcpy(b.data(), &mark, 2);
    std::memcpy(b.data() + 2, &nn, 2);
    const quint32 centre = qToLittleEndian<quint32>(7074000), width = qToLittleEndian<quint32>(25000),
                  seq = qToLittleEndian<quint32>(1);
    std::memcpy(b.data() + 4, &centre, 4);
    std::memcpy(b.data() + 8, &width, 4);
    std::memcpy(b.data() + 12, &seq, 4);
    for (int i = 0; i < n; ++i) { b[16 + i] = static_cast<char>(-120); }   // -120 at zoom 4 -> -126 dBm
    return b;
}

QByteArray audioFrame(int samples, float value = 0.5f)
{
    TciAudioHeader h;
    h.sampleRate = 24000;
    h.format = 3;
    h.length = static_cast<quint32>(samples);
    h.type = 1;
    h.channels = 1;
    QByteArray b = encodeTciAudioHeader(h);
    for (int i = 0; i < samples; ++i) { b.append(reinterpret_cast<const char*>(&value), 4); }
    return b;
}

// The radio's TX_CHRONO: the 64-byte header only, asking for `samples`.
QByteArray chronoFrame(int samples)
{
    TciAudioHeader h;
    h.sampleRate = 24000;
    h.format = 3;
    h.length = static_cast<quint32>(samples);
    h.type = 3;
    h.channels = 1;
    return encodeTciAudioHeader(h);
}

// What the engine hands a seam backend: interleaved int16 stereo.
QByteArray int16Stereo(int frames, qint16 value)
{
    QByteArray b;
    for (int i = 0; i < frames * 2; ++i) { b.append(reinterpret_cast<const char*>(&value), 2); }
    return b;
}

int moxCount(const QSignalSpy& spy)
{
    int n = 0;
    for (const auto& a : spy) { if (a.at(0).value<TransmitDelta>().mox) { ++n; } }
    return n;
}
bool lastMox(const QSignalSpy& spy)
{
    for (auto it = spy.crbegin(); it != spy.crend(); ++it) {
        if (const auto m = it->at(0).value<TransmitDelta>().mox) { return *m; }
    }
    return false;
}
std::optional<int> lastPower(const QSignalSpy& spy)
{
    for (auto it = spy.crbegin(); it != spy.crend(); ++it) {
        if (const auto p = it->at(0).value<TransmitDelta>().rfPower) { return *p; }
    }
    return std::nullopt;
}
std::optional<double> meterValue(const QSignalSpy& spy, const char* id)
{
    for (auto it = spy.crbegin(); it != spy.crend(); ++it) {
        if (it->at(0).toString() == QLatin1String(id)) { return it->at(1).toDouble(); }
    }
    return std::nullopt;
}

// One fake radio socket server; keeps what the backend sent.
struct FakeRadio {
    explicit FakeRadio(const QString& name)
        : server(name, QWebSocketServer::NonSecureMode)
    {
        listening = server.listen(QHostAddress::LocalHost, 0);
        QObject::connect(&server, &QWebSocketServer::newConnection, [this] {
            socket = server.nextPendingConnection();
            ++connections;
            QObject::connect(socket, &QWebSocket::textMessageReceived,
                             [this](const QString& t) { received << t; });
            QObject::connect(socket, &QWebSocket::binaryMessageReceived,
                             [this](const QByteArray& f) { binary << f; });
            if (onConnect) { onConnect(socket); }
        });
    }
    quint16 port() const { return server.serverPort(); }
    QWebSocketServer server;
    QWebSocket* socket = nullptr;
    QStringList received;
    QList<QByteArray> binary;
    int connections = 0;
    bool listening = false;
    std::function<void(QWebSocket*)> onConnect;
};

QByteArray unlocked() { return QByteArray(kState).replace("\"lock\":1", "\"lock\":0"); }

// One fake radio pair with a backend connected to it. The Panel greets with `state`.
struct Session {
    // token: a pairing token saved for this fake radio BEFORE the backend connects.
    // txLagLimitMs: the slow-link limit (X6200Backend::kTxLinkLagMs); generous here, as
    // these fakes ask for TX audio at test pace, not the radio's 47 a second.
    explicit Session(const QByteArray& state, int settleMs = 1500, const QString& token = {},
                     int txLagLimitMs = 60000)
        : panel(QStringLiteral("fake-panel")), tci(QStringLiteral("fake-tci")), connectedSpy(&backend, &IRadioBackend::connected),
          sliceSpy(&backend, &IRadioBackend::sliceChanged), disconnectedSpy(&backend, &IRadioBackend::disconnected)
    {
        panel.onConnect = [state](QWebSocket* s) {
            s->sendTextMessage(QStringLiteral("hello OpenX6X00 - v0.3.14 1560037428"));
            s->sendTextMessage(QStringLiteral("state ") + QString::fromUtf8(state));
        };
        RadioConnectRequest req;
        req.host = QStringLiteral("127.0.0.1");
        req.params.insert(QStringLiteral("x6200.panelPort"), panel.port());
        req.params.insert(QStringLiteral("x6200.tciPort"), tci.port());
        req.params.insert(QStringLiteral("x6200.settleMs"), settleMs);
        req.params.insert(QStringLiteral("x6200.txLagLimitMs"), txLagLimitMs);
        credentialId = x6200CredentialId(req.host, panel.port());
        X6200Credentials::forget(credentialId);
        if (!token.isEmpty()) { X6200Credentials::setSession(credentialId, token); }
        backend.connectRadio(req);
    }
    ~Session() { X6200Credentials::forget(credentialId); }
    // Connected, and the backend's own handshake has reached the fakes.
    bool ready()
    {
        if (!QTest::qWaitFor([&] { return connectedSpy.count() == 1 && panel.socket && tci.socket
                                          && tci.received.contains(QStringLiteral("audio_start:0;")); })) {
            return false;
        }
        sliceSpy.clear();
        return true;
    }
    void sendState(const QByteArray& state) { panel.socket->sendTextMessage(QStringLiteral("state ") + QString::fromUtf8(state)); }
    QStringList tciRequests() const
    {
        QStringList out;
        for (const QString& t : tci.received) {
            if (!t.startsWith(QLatin1String("audio_"))) { out << t; }
        }
        return out;
    }
    int sliceCountWith(bool (*pick)(const SliceDelta&)) const
    {
        int n = 0;
        for (const auto& a : sliceSpy) { if (pick(a.at(1).value<SliceDelta>())) { ++n; } }
        return n;
    }
    QString credentialId;
    FakeRadio panel;
    FakeRadio tci;
    X6200Backend backend;
    QSignalSpy connectedSpy;
    QSignalSpy sliceSpy;
    QSignalSpy disconnectedSpy;
};

const QString kToken = QStringLiteral("0123456789abcdef0123456789abcdef");

// The fake Panel says the backend is paired (role operate) and who holds control; waits
// until the backend has published both.
bool becomePaired(Session& r, const QString& ctl = QStringLiteral("ctl local 0"))
{
    QSignalSpy st(&r.backend, &IRadioBackend::extensionStatus);
    r.panel.socket->sendTextMessage(QStringLiteral("role operate 1 AetherSDR test"));
    r.panel.socket->sendTextMessage(ctl);
    return QTest::qWaitFor([&] { return st.count() >= 2; });
}

// One Panel line from the fake radio, waited until the backend has processed it
// (every valid role/ctl line publishes the pairing status).
bool sendInfoLine(Session& r, const QString& line)
{
    QSignalSpy st(&r.backend, &IRadioBackend::extensionStatus);
    r.panel.socket->sendTextMessage(line);
    return QTest::qWaitFor([&] { return st.count() >= 1; });
}

// What the Panel received beyond the stream setup and keep-alive.
QStringList panelCommands(const Session& r)
{
    QStringList out;
    for (const QString& t : r.panel.received) {
        // The stream's own setup (and the raw-spectrum request) are not commands.
        if (t != QLatin1String("screen 0") && t != QLatin1String("panel 1") && !t.startsWith(QLatin1String("ping "))
            && t != QLatin1String("psd?")) {
            out << t;
        }
    }
    return out;
}

QStringList g_warnLog;
void captureWarnings(QtMsgType, const QMessageLogContext&, const QString& msg) { g_warnLog << msg; }

}  // namespace

class X6200BackendTest : public QObject {
    Q_OBJECT

    static bool allowedPanelText(const QString& t)
    {
        static const QRegularExpression re(QStringLiteral("^(screen 0|panel 1|ping [0-9]+|psd\\?)$"));
        return re.match(t).hasMatch();
    }
    static bool allowedTciText(const QString& t)
    {
        // Written out independently of the production whitelist; `trx` is not in it.
        static const QRegularExpression re(QStringLiteral(
            "\\A(audio_samplerate:24000|audio_stream_sample_type:float32|audio_stream_channels:1|audio_start:0|audio_stop:0"
            "|vfo:0,0,[0-9]+|modulation:0,[a-z]+|rx_filter_band:0,[0-9]+,[0-9]+|agc_mode:0,[a-z]+);\\z"));
        return re.match(t).hasMatch();
    }
    static void verifyTciClean(const QStringList& texts)
    {
        for (const QString& t : texts) {
            QVERIFY2(allowedTciText(t), qPrintable(t));
            QVERIFY2(!t.contains(QLatin1String("trx")), qPrintable(t));
        }
    }

private slots:
    // The pairing tests save a token: keep it out of the real keychain.
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void viewOnlySession()
    {
        FakeRadio panel(QStringLiteral("fake-panel"));
        FakeRadio tci(QStringLiteral("fake-tci"));
        QVERIFY(panel.listening && tci.listening);
        panel.onConnect = [](QWebSocket* s) {
            s->sendTextMessage(QStringLiteral("hello OpenX6X00 - v0.3.14 1560037428"));
            s->sendTextMessage(QStringLiteral("role view 0 -"));
            s->sendTextMessage(QStringLiteral("state ") + QString::fromUtf8(kState));
        };

        X6200Backend backend;
        QStringList order;
        QSignalSpy connectedSpy(&backend, &IRadioBackend::connected);
        QSignalSpy disconnectedSpy(&backend, &IRadioBackend::disconnected);
        QSignalSpy errorSpy(&backend, &IRadioBackend::connectionError);
        QSignalSpy sliceSpy(&backend, &IRadioBackend::sliceChanged);
        QSignalSpy panSpy(&backend, &IRadioBackend::panCenterBandwidthChanged);
        QSignalSpy spectrumSpy(&backend, &IRadioBackend::spectrumFrameReady);
        QSignalSpy meterDefSpy(&backend, &IRadioBackend::meterDefined);
        QSignalSpy meterSpy(&backend, &IRadioBackend::meterUpdate);
        QSignalSpy rfgInfoSpy(&backend, &IRadioBackend::panRfGainInfoChanged);
        QSignalSpy rfgSpy(&backend, &IRadioBackend::panRfGainChanged);
        QSignalSpy preInfoSpy(&backend, &IRadioBackend::panPreampInfoChanged);
        QSignalSpy preSpy(&backend, &IRadioBackend::panPreampChanged);
        QSignalSpy attInfoSpy(&backend, &IRadioBackend::panAttenuatorInfoChanged);
        QSignalSpy attSpy(&backend, &IRadioBackend::panAttenuatorChanged);
        QSignalSpy audioSpy(&backend, &IRadioBackend::audioFrameReady);
        QSignalSpy sliceAudioSpy(&backend, &IRadioBackend::sliceAudioFrameReady);
        connect(&backend, &IRadioBackend::connected, this, [&] { order << "connected"; });
        connect(&backend, &IRadioBackend::capabilitiesChanged, this, [&] { order << "caps"; });
        connect(&backend, &IRadioBackend::panCenterBandwidthChanged, this, [&] { order << "pan"; });
        connect(&backend, &IRadioBackend::sliceChanged, this, [&] { order << "slice"; });

        QVERIFY(backend.capabilities().canTransmit);
        QCOMPARE(backend.capabilities().family, QStringLiteral("x6200"));
        QVERIFY(backend.ownsRxAudio());

        RadioConnectRequest req;
        req.host = QStringLiteral("127.0.0.1");
        req.params.insert(QStringLiteral("x6200.panelPort"), panel.port());
        req.params.insert(QStringLiteral("x6200.tciPort"), tci.port());
        backend.connectRadio(req);

        QTRY_COMPARE(connectedSpy.count(), 1);
        QVERIFY(errorSpy.isEmpty());
        QVERIFY(backend.isConnected());
        QVERIFY(order.indexOf("connected") < order.indexOf("caps"));
        QVERIFY(order.indexOf("caps") < order.indexOf("pan"));
        QVERIFY(order.indexOf("pan") < order.indexOf("slice"));

        // Pan: centre = dial, width = 100 kHz / zoom 4.
        QVERIFY(panSpy.count() >= 1);
        QCOMPARE(panSpy.first().at(0).toString(), QStringLiteral("0"));
        QVERIFY(std::abs(panSpy.first().at(1).toDouble() - 7.074) < 1e-9);
        QVERIFY(std::abs(panSpy.first().at(2).toDouble() - 0.025) < 1e-9);

        // Slice 0: frequency, DIGU, and DIGU's filter above the dial.
        QCOMPARE(sliceSpy.count(), 1);
        QCOMPARE(sliceSpy.first().at(0).toInt(), 0);
        const auto first = sliceSpy.first().at(1).value<SliceDelta>();
        QVERIFY(first.frequency && std::abs(*first.frequency - 7.074) < 1e-9);
        QCOMPARE(first.mode.value_or(QString()), QStringLiteral("DIGU"));
        QCOMPARE(first.filterLow.value_or(-1), 100);
        QCOMPARE(first.filterHigh.value_or(-1), 2900);
        QVERIFY(first.inUse.value_or(false));
        QVERIFY(first.txSlice.value_or(false));
        // P3: the receive front end as the radio has it, in the same first slice delta.
        QCOMPARE(first.nb.value_or(true), false);
        QCOMPARE(first.nr.value_or(true), false);
        QCOMPARE(first.squelchOn.value_or(true), false);
        QCOMPARE(rfgInfoSpy.count(), 1);
        QCOMPARE(rfgInfoSpy.first().at(1).toInt(), 0);
        QCOMPARE(rfgInfoSpy.first().at(2).toInt(), 100);
        QCOMPARE(rfgInfoSpy.first().at(4).toString(), QStringLiteral("%"));
        QCOMPARE(rfgSpy.count(), 1);
        QCOMPARE(rfgSpy.first().at(1).toInt(), 63);
        QCOMPARE(preInfoSpy.first().at(1).toStringList(), (QStringList{QStringLiteral("OFF"), QStringLiteral("PRE")}));
        QCOMPARE(attInfoSpy.first().at(1).toStringList(), (QStringList{QStringLiteral("OFF"), QStringLiteral("ATT")}));
        QCOMPARE(preSpy.first().at(1).toInt(), 0);
        QCOMPARE(attSpy.first().at(1).toInt(), 0);
        // View-only (role view): the controls are greyed with the pairing sentence.
        QVERIFY(backend.capabilities().receiveControlsLockedReason.contains(QStringLiteral("%1")));

        QCOMPARE(meterDefSpy.count(), 4);   // SLC:LEVEL, TX:FWDPWR, TX:MICPEAK, TX:SWR (no ALC yet)
        const auto def = meterDefSpy.first().at(0).value<MeterDef>();
        QCOMPARE(def.source, QStringLiteral("SLC"));
        QCOMPARE(def.name, QStringLiteral("LEVEL"));
        QCOMPARE(def.unit, QStringLiteral("dBm"));

        // The radio's stream: S-meter, one spectrum frame, one RX audio frame.
        QTRY_VERIFY(panel.socket && tci.socket);
        QTRY_VERIFY(panel.received.contains(QStringLiteral("panel 1")));
        QTRY_VERIFY(tci.received.contains(QStringLiteral("audio_start:0;")));
        panel.socket->sendTextMessage(QStringLiteral("m -115.8"));
        panel.socket->sendBinaryMessage(spectrumFrame(1024));
        tci.socket->sendBinaryMessage(audioFrame(1024));

        QTRY_COMPARE(spectrumSpy.count(), 1);
        QCOMPARE(spectrumSpy.first().at(0).toInt(), 0);
        const QByteArray bytes = spectrumSpy.first().at(1).toByteArray();
        QCOMPARE(bytes.size(), qsizetype(1024 * sizeof(float)));
        float f0;
        std::memcpy(&f0, bytes.constData(), 4);
        QCOMPARE(f0, -126.0f);                       // -120 - 3*log2(4), preamp off

        QTRY_COMPARE(meterSpy.count(), 1);
        QCOMPARE(meterSpy.first().at(0).toString(), QStringLiteral("SLC:LEVEL"));
        QCOMPARE(meterSpy.first().at(1).toDouble(), -115.8);

        QTRY_COMPARE(audioSpy.count(), 1);
        QTRY_COMPARE(sliceAudioSpy.count(), 1);
        const auto pcm = audioSpy.first().at(0).value<PcmFrame>();
        QCOMPARE(pcm.stream().format.sampleRateHz, 24000);
        QCOMPARE(pcm.stream().format.channels(), 2);
        QCOMPARE(pcm.frameCount(), qsizetype(1024));
        QCOMPARE(pcm.samples().at(0), 0.5f);
        QCOMPARE(pcm.samples().at(1), 0.5f);         // L = R
        QCOMPARE(sliceAudioSpy.first().at(0).toInt(), 0);

        // Radio TX state: spectrum is not drawn while the radio transmits.
        const int specBefore = spectrumSpy.count();
        panel.socket->sendTextMessage(QStringLiteral("state ")
            + QString::fromUtf8(QByteArray(kState).replace("\"tx\":0", "\"tx\":1")));
        QTest::qWait(100);
        panel.socket->sendBinaryMessage(spectrumFrame(1024));
        QTest::qWait(150);
        QCOMPARE(spectrumSpy.count(), specBefore);
        panel.socket->sendTextMessage(QStringLiteral("state ") + QString::fromUtf8(kState));
        QTest::qWait(100);

        // A change at the radio: only what changed is published.
        sliceSpy.clear();
        panSpy.clear();
        panel.socket->sendTextMessage(QStringLiteral("state ")
            + QString::fromUtf8(QByteArray(kState).replace("7074000", "7075000")));
        QTRY_COMPARE(sliceSpy.count(), 1);
        const auto moved = sliceSpy.first().at(1).value<SliceDelta>();
        QVERIFY(moved.frequency && std::abs(*moved.frequency - 7.075) < 1e-9);
        QVERIFY(!moved.mode);
        QVERIFY(!moved.filterLow);
        QCOMPARE(panSpy.count(), 1);
        QVERIFY(std::abs(panSpy.first().at(1).toDouble() - 7.075) < 1e-9);
        // An identical state publishes nothing.
        sliceSpy.clear();
        panSpy.clear();
        panel.socket->sendTextMessage(QStringLiteral("state ")
            + QString::fromUtf8(QByteArray(kState).replace("7074000", "7075000")));
        QTest::qWait(150);
        QCOMPARE(sliceSpy.count(), 0);
        QCOMPARE(panSpy.count(), 0);

        // A new boot number: the next state is a full refresh, even unchanged.
        panel.socket->sendTextMessage(QStringLiteral("hello OpenX6X00 - v0.3.14 999"));
        panel.socket->sendTextMessage(QStringLiteral("state ")
            + QString::fromUtf8(QByteArray(kState).replace("7074000", "7075000")));
        QTRY_COMPARE(sliceSpy.count(), 1);
        const auto refreshed = sliceSpy.first().at(1).value<SliceDelta>();
        QVERIFY(refreshed.frequency && refreshed.mode && refreshed.filterLow && refreshed.modeList);

        // The radio is locked (kState has lock 1): frequency and mode are refused at once,
        // nothing is sent, and the UI is told the radio's own values.
        sliceSpy.clear();
        const QStringList panelSeen = panel.received;
        const QStringList tciSeen = tci.received;
        backend.setSliceFrequency(0, 14.074e6);
        backend.setSliceMode(0, QStringLiteral("USB"));
        backend.setPanCenter(QStringLiteral("0"), 14.074e6, IRadioBackend::PanCenterIntent::Drag);
        backend.invokeExtension(QStringLiteral("x6200"), QStringLiteral("anything"), 0);
        QVERIFY(sliceSpy.count() >= 2);
        const auto snap = sliceSpy.first().at(1).value<SliceDelta>();
        QVERIFY(snap.frequency && std::abs(*snap.frequency - 7.075) < 1e-9);   // the radio's, not 14.074
        const auto snapMode = sliceSpy.at(1).at(1).value<SliceDelta>();
        QCOMPARE(snapMode.mode.value_or(QString()), QStringLiteral("DIGU"));
        QTest::qWait(250);
        QCOMPARE(panel.received, panelSeen);
        QCOMPARE(tci.received, tciSeen);
        for (const QString& t : panel.received) { QVERIFY2(allowedPanelText(t), qPrintable(t)); }
        verifyTciClean(tci.received);
        QCOMPARE(panel.connections, 1);
        QCOMPARE(tci.connections, 1);

        // Disconnect: once, and silence afterwards even while the fakes keep talking.
        QCOMPARE(disconnectedSpy.count(), 0);
        backend.disconnectRadio();
        QCOMPARE(disconnectedSpy.count(), 1);
        QVERIFY(!backend.isConnected());
        backend.disconnectRadio();
        QCOMPARE(disconnectedSpy.count(), 1);
        const int slices = sliceSpy.count(), pans = panSpy.count(), specs = spectrumSpy.count(),
                  meters = meterSpy.count(), audios = audioSpy.count(), sliceAudios = sliceAudioSpy.count();
        if (panel.socket && panel.socket->isValid()) {
            panel.socket->sendTextMessage(QStringLiteral("state ")
                + QString::fromUtf8(QByteArray(kState).replace("7074000", "7076000")));
            panel.socket->sendTextMessage(QStringLiteral("m -90.0"));
            panel.socket->sendBinaryMessage(spectrumFrame(1024));
        }
        if (tci.socket && tci.socket->isValid()) { tci.socket->sendBinaryMessage(audioFrame(1024)); }
        QTest::qWait(300);
        QCOMPARE(sliceSpy.count(), slices);
        QCOMPARE(panSpy.count(), pans);
        QCOMPARE(spectrumSpy.count(), specs);
        QCOMPARE(meterSpy.count(), meters);
        QCOMPARE(audioSpy.count(), audios);
        QCOMPARE(sliceAudioSpy.count(), sliceAudios);
        QCOMPARE(disconnectedSpy.count(), 1);
        QVERIFY(errorSpy.isEmpty());
        // The stream was stopped politely, with an allowed text.
        QVERIFY(tci.received.contains(QStringLiteral("audio_stop:0;")));
        verifyTciClean(tci.received);
    }

    void capabilitiesDeclareFrequencyControl()
    {
        X6200Backend backend;
        const RadioCapabilities c = backend.capabilities();
        QCOMPARE(c.sliceFrequencyControl.authority, SliceFrequencyControl::Authority::Radio);
        QCOMPARE(c.sliceFrequencyControl.minimumHz, qint64(100000));
        QCOMPARE(c.sliceFrequencyControl.maximumHz, qint64(137000000));
        QCOMPARE(c.tuningMinHz, 100000.0);
        QCOMPARE(c.tuningMaxHz, 137000000.0);
        QVERIFY(!c.receiveModeControl.has_value());
        QVERIFY(!c.receiveFilterControl.has_value());
        QVERIFY(c.canTransmit);
        QVERIFY(c.takesTxAudioOverSeam);
        QVERIFY(!c.hostModulates);
        QVERIFY(c.hasRadioPttReadback);
        QVERIFY(c.transmitDriveControl.has_value());
        QVERIFY(!c.transmitDriveControl->tunePowerAppliesLive);
        QCOMPARE(c.txPowerMaxWatts, 8.0);
        QVERIFY(c.hasTuner);                                   // the radio's own ATU (stage 3)
        QVERIFY(!c.hasTunerMemories);
        // A network jitter cushion for TCI receive audio (measured lateness up to 108 ms).
        QVERIFY(c.receiveAudioPlayout.has_value());
        QCOMPARE(c.receiveAudioPlayout->prefillMs, 150);
        QCOMPARE(c.receiveAudioPlayout->bufferCapMs, 400);
    }

    void tciWhitelist()
    {
        for (const char* ok : {"vfo:0,0,7080000;", "vfo:0,0,1;", "vfo:0,0,9999999999;",
                               "modulation:0,usb;", "modulation:0,wfm;", "modulation:0,digl;",
                               "rx_filter_band:0,300,2700;", "rx_filter_band:0,0,999999;",
                               "agc_mode:0,off;", "agc_mode:0,auto;", "audio_start:0;", "audio_stop:0;",
                               "trx:0,true,tci;", "trx:0,false;", "drive:0,0;", "drive:0,7;", "drive:0,10;",
                               "drive:0,99;", "drive:0,100;", "rit_offset:0,0;", "rit_offset:0,100;",
                               "rit_offset:0,-1500;", "rit_offset:0,1500;",
                               "cw_macros:0,CQ TEST K5PTB;", "cw_macros:0,5NN~ TU^ 73*;", "cw_macros_stop;"}) {
            QVERIFY2(X6200TciLink::isAllowedText(QString::fromLatin1(ok)), ok);
        }
        for (const char* bad : {"trx:0,true;", "trx:0,false,tci;", "trx:0,true,tci", "trx:1,false;",
                                "trx:1,true,tci;", "trx:0,TRUE,tci;", "trx:0,false;\n", "trx:0,true,tci;\n",
                                "trx:0,true,tci;trx:0,false;", "drive:0,101;", "drive:0,-1;", "drive:0,05;",
                                "drive:0,00;", "drive:0,1000;", "drive:0,;", "drive:0,10.5;", "drive:1,10;",
                                "drive:0,10;\n", "drive:0,10", "drive:0,10;drive:0,20;", "tune:0,true;",
                                "rit_enable:0,true;", "rit_offset:0,-0;", "rit_offset:0,0100;",
                                "rit_offset:1,100;", "rit_offset:0,100", "rit_offset:0,99999;",
                                "rit_offset:0,+100;", "xit_offset:0,10;",
                                "cw_macros_speed:20;", "cw_macros:0,;", "cw_macros:1,CQ;", "cw_macros:0,CQ",
                                "cw_macros:0,CQ;\n", "cw_macros:0,CQ;trx:0,true,tci;", "cw_macros:0,A;B;",
                                "cw_macros:0,A,B;", "cw_macros:0,A:B;", "cw_macros:0,<SK>;", "cw_macros:0,|AR|;",
                                "cw_macros:0,\xc3\x89;", "cw_macros_stop", "cw_macros_stop:0;",
                                "cw_macros_empty:0;", "vfo:0,0,abc;", "vfo:0,0,;", "vfo:0,0,12345678901;",
                                "vfo:0,1,7000000;", "vfo:1,0,7000000;", "vfo:0,0,-7000000;",
                                "vfo:0,0,7000000;trx:0,true,tci;", "vfo:0,0,7000000;\n",
                                "modulation:0,fm;", "modulation:0,USB;", "modulation:1,usb;",
                                "rx_filter_band:0,-100,2900;", "rx_filter_band:0,100,;",
                                "rx_filter_band:0,1000000,2900;", "rx_filter_band:0,100,2900,5;",
                                "agc_mode:0,med;", "agc_mode:1,fast;", "agc_mode:0,fast", ""}) {
            QVERIFY2(!X6200TciLink::isAllowedText(QString::fromLatin1(bad)), bad);
        }
    }

    // The link on its own against a fake TCI server: transmit plumbing (M3).
    void linkTransmitPlumbing()
    {
        FakeRadio tci(QStringLiteral("fake-tci-link"));
        QVERIFY(tci.listening);
        X6200TciLink link;
        QSignalSpy chronoSpy(&link, &X6200TciLink::txChrono);
        QSignalSpy replySpy(&link, &X6200TciLink::trxReply);
        const std::vector<float> samples = {0.25f, -0.25f, 0.5f};

        // Not open: nothing goes anywhere.
        QVERIFY(!link.requestUnkey());
        QVERIFY(!link.requestKey());
        QVERIFY(!link.sendTxAudio(samples));

        link.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/").arg(tci.port())));
        QTRY_VERIFY(tci.socket && tci.received.contains(QStringLiteral("audio_start:0;")));

        // An unkey is never gated on a key having been requested.
        tci.received.clear();
        QVERIFY(link.requestUnkey());
        QTRY_COMPARE(tci.received, QStringList{QStringLiteral("trx:0,false;")});

        // Audio is refused until a key is requested; nothing reaches the wire.
        QVERIFY(!link.sendTxAudio(samples));
        QTest::qWait(100);
        QVERIFY(tci.binary.isEmpty());

        QVERIFY(link.requestKey());
        QTRY_VERIFY(tci.received.contains(QStringLiteral("trx:0,true,tci;")));
        QVERIFY(link.sendTxAudio(samples));
        QTRY_COMPARE(tci.binary.size(), 1);
        const auto frame = parseTciAudio(tci.binary.first());
        QVERIFY(frame.has_value());
        QCOMPARE(frame->header.type, quint32{2});
        QCOMPARE(frame->samples, samples);
        QVERIFY(!link.sendTxAudio({}));
        QVERIFY(link.requestDrive(40));
        QVERIFY(!link.requestDrive(101));
        QTRY_VERIFY(tci.received.contains(QStringLiteral("drive:0,40;")));
        QVERIFY(!tci.received.contains(QStringLiteral("drive:0,101;")));

        // After an unkey the audio path is shut again.
        QVERIFY(link.requestUnkey());
        QVERIFY(!link.sendTxAudio(samples));

        // TX_CHRONO: only the exact header in our format is answered.
        TciAudioHeader h;
        h.sampleRate = 24000;
        h.format = 3;
        h.length = 512;
        h.type = 3;
        h.channels = 1;
        tci.socket->sendBinaryMessage(encodeTciAudioHeader(h));
        QTRY_COMPARE(chronoSpy.count(), 1);
        QCOMPARE(chronoSpy.first().at(0).toInt(), 512);
        tci.socket->sendBinaryMessage(encodeTciAudioHeader(h) + QByteArray(512 * 4, '\0'));
        h.sampleRate = 48000;
        tci.socket->sendBinaryMessage(encodeTciAudioHeader(h));
        QTest::qWait(150);
        QCOMPARE(chronoSpy.count(), 1);

        // A trx text reply surfaces as trxReply; other text does not.
        tci.socket->sendTextMessage(QStringLiteral("vfo:0,0,7000000;"));
        tci.socket->sendTextMessage(QStringLiteral("trx:0,false;"));
        QTRY_COMPARE(replySpy.count(), 1);
        QCOMPARE(replySpy.first().at(0).toBool(), false);
        tci.socket->sendTextMessage(QStringLiteral("trx:0,true;"));
        QTRY_COMPARE(replySpy.count(), 2);
        QCOMPARE(replySpy.at(1).at(0).toBool(), true);

        link.close();
    }

    // close() with a key outstanding unkeys first, then stops the audio.
    void linkCloseUnkeysBeforeAudioStop()
    {
        FakeRadio tci(QStringLiteral("fake-tci-close"));
        QVERIFY(tci.listening);
        X6200TciLink link;
        link.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/").arg(tci.port())));
        QTRY_VERIFY(tci.socket && tci.received.contains(QStringLiteral("audio_start:0;")));
        QVERIFY(link.requestKey());
        QTRY_VERIFY(tci.received.contains(QStringLiteral("trx:0,true,tci;")));
        tci.received.clear();
        link.close();
        QTRY_COMPARE(tci.received, (QStringList{QStringLiteral("trx:0,false;"), QStringLiteral("audio_stop:0;")}));
    }

    // Without a key outstanding, close() sends only audio_stop.
    void linkCloseWithoutKeySendsNoTrx()
    {
        FakeRadio tci(QStringLiteral("fake-tci-close2"));
        QVERIFY(tci.listening);
        X6200TciLink link;
        link.open(QUrl(QStringLiteral("ws://127.0.0.1:%1/").arg(tci.port())));
        QTRY_VERIFY(tci.socket && tci.received.contains(QStringLiteral("audio_start:0;")));
        tci.received.clear();
        link.close();
        QTRY_COMPARE(tci.received, QStringList{QStringLiteral("audio_stop:0;")});
    }

    // 1. A request goes out as exactly one vfo; the model moves only on the Panel's state.
    void frequencyRequestMovesModelOnlyOnState()
    {
        Session r(unlocked(), 400);
        QVERIFY(r.ready());
        const QStringList panelSeen = r.panel.received;
        r.backend.setSliceFrequency(0, 7.080e6);
        QTest::qWait(150);
        QCOMPARE(r.tciRequests(), QStringList{QStringLiteral("vfo:0,0,7080000;")});
        QCOMPARE(r.panel.received, panelSeen);
        QCOMPARE(r.sliceSpy.count(), 0);                     // no optimistic change here

        r.sendState(QByteArray(unlocked()).replace("7074000", "7080000"));
        QTRY_COMPARE(r.sliceSpy.count(), 1);
        const auto d = r.sliceSpy.first().at(1).value<SliceDelta>();
        QVERIFY(d.frequency && std::abs(*d.frequency - 7.080) < 1e-9);
        // Confirmed: the settle expiry must not re-publish anything afterwards.
        QTest::qWait(600);
        QCOMPARE(r.sliceSpy.count(), 1);
        verifyTciClean(r.tci.received);
    }

    // 2. A dragged tune is coalesced: the first goes at once, the rest collapse to the latest.
    void frequencyIsCoalesced()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        for (int i = 0; i < 20; ++i) { r.backend.setSliceFrequency(0, 7.0e6 + 1000.0 * i); }
        QTest::qWait(250);
        const QStringList reqs = r.tciRequests();
        QVERIFY2(reqs.size() >= 1 && reqs.size() <= 2, qPrintable(reqs.join(' ')));
        QCOMPARE(reqs.last(), QStringLiteral("vfo:0,0,7019000;"));
        // A later, separate request is sent too (the window really closes).
        r.backend.setSliceFrequency(0, 7.100e6);
        QTRY_VERIFY(r.tciRequests().contains(QStringLiteral("vfo:0,0,7100000;")));
        verifyTciClean(r.tci.received);
    }

    // 3. A request the radio never honours: nothing before the settle time, the radio's value after.
    void unconfirmedRequestSnapsBackAfterSettle()
    {
        Session r(unlocked(), 400);
        QVERIFY(r.ready());
        r.backend.setSliceFrequency(0, 7.080e6);
        QTest::qWait(200);
        QCOMPARE(r.sliceSpy.count(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(r.sliceSpy.count(), 1, 1500);
        const auto d = r.sliceSpy.first().at(1).value<SliceDelta>();
        QVERIFY(d.frequency && std::abs(*d.frequency - 7.074) < 1e-9);
        // Once only.
        QTest::qWait(500);
        QCOMPARE(r.sliceSpy.count(), 1);
    }

    // A refused second request while the first still settles must not flicker the stale value.
    void noStaleRepublishWhileSettling()
    {
        Session r(unlocked(), 600);
        QVERIFY(r.ready());
        r.backend.setSliceFrequency(0, 7.080e6);
        r.backend.setSliceFrequency(0, 70.0e6);              // out of range: refused, but 7.080 is settling
        r.backend.setPanCenter(QStringLiteral("0"), 14.0e6, IRadioBackend::PanCenterIntent::Drag);
        QTest::qWait(300);
        QCOMPARE(r.sliceSpy.count(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(r.sliceSpy.count(), 1, 1500);
    }

    // 4. A locked radio refuses a tune and a mode change: nothing sent, snap back at once.
    void lockedRadioSendsNothing()
    {
        Session r(kState, 5000);                              // kState has lock 1
        QVERIFY(r.ready());
        r.backend.setSliceFrequency(0, 7.080e6);
        QCOMPARE(r.sliceSpy.count(), 1);                      // synchronous
        const auto d = r.sliceSpy.first().at(1).value<SliceDelta>();
        QVERIFY(d.frequency && std::abs(*d.frequency - 7.074) < 1e-9);
        r.backend.setSliceMode(0, QStringLiteral("USB"));
        QCOMPARE(r.sliceSpy.count(), 2);
        QCOMPARE(r.sliceSpy.at(1).at(1).value<SliceDelta>().mode.value_or(QString()), QStringLiteral("DIGU"));
        QTest::qWait(150);
        QVERIFY(r.tciRequests().isEmpty());
    }

    // 5. Outside the radio's own ranges: nothing sent, snap back.
    void outOfRangeSendsNothing()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        int expected = 0;
        for (const double hz : {60.0e6, 70.0e6, 50000.0, 140.0e6, 0.0, -1.0, 1.0e11}) {
            r.backend.setSliceFrequency(0, hz);
            QCOMPARE(r.sliceSpy.count(), ++expected);
        }
        r.backend.setSliceFrequency(0, std::nan(""));
        QCOMPARE(r.sliceSpy.count(), ++expected);
        QTest::qWait(150);
        QVERIFY(r.tciRequests().isEmpty());
        // The edges of both ranges are accepted.
        for (const double hz : {100000.0, 55.0e6, 87.5e6, 137.0e6}) {
            r.backend.setSliceFrequency(0, hz);
            QTest::qWait(70);
        }
        QCOMPARE(r.tciRequests().size(), 4);
    }

    // 6. Mode, filter and AGC requests, with the filter mapped through the radio's mode.
    void modeFilterAndAgcRequests()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        r.backend.setSliceMode(0, QStringLiteral("USB"));
        r.backend.setSliceMode(0, QStringLiteral("RTTY"));    // unknown: refused
        r.backend.setSliceFilter(0, 300, 2700);               // DIGU: the edges as they are
        r.backend.setSliceAgc(0, QStringLiteral("fast"), 50);
        r.backend.setSliceAgc(0, QStringLiteral("bogus"), 0); // unknown: refused
        QTest::qWait(150);
        QCOMPARE(r.tciRequests(), (QStringList{"modulation:0,usb;", "rx_filter_band:0,300,2700;",
                                               "agc_mode:0,fast;"}));
        // Impossible filters are refused: nothing more is sent.
        r.backend.setSliceFilter(0, -2700, -300);             // negative edges on an upper sideband
        r.backend.setSliceFilter(0, 2900, 100);               // inverted
        r.backend.setSliceFilter(0, 100, 30000);              // wider than the radio goes
        QTest::qWait(150);
        QCOMPARE(r.tciRequests().size(), 3);

        // LSB: the slice's negative edges become the radio's positive ones.
        r.sendState(QByteArray(unlocked()).replace("\"mode\":3", "\"mode\":0"));
        QTRY_VERIFY(r.sliceCountWith([](const SliceDelta& d) { return d.mode && *d.mode == QLatin1String("LSB"); }) >= 1);
        r.backend.setSliceFilter(0, -2700, -300);
        QTRY_COMPARE(r.tciRequests().size(), 4);
        QCOMPARE(r.tciRequests().last(), QStringLiteral("rx_filter_band:0,300,2700;"));

        // CW: the width about the key tone (kt 700).
        QTest::qWait(80);
        r.sendState(QByteArray(unlocked()).replace("\"mode\":3", "\"mode\":4"));
        QTest::qWait(100);
        r.backend.setSliceFilter(0, -250, 250);
        QTRY_COMPARE(r.tciRequests().size(), 5);
        QCOMPARE(r.tciRequests().last(), QStringLiteral("rx_filter_band:0,450,950;"));
        verifyTciClean(r.tci.received);
    }

    // A filter sent right after a mode change, before the radio confirms the mode, is
    // mapped for the NEW mode: DIGU -> LSB with LSB's negative edges.
    void filterFollowsAPendingModeChange()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        r.backend.setSliceMode(0, QStringLiteral("LSB"));
        r.backend.setSliceFilter(0, -2700, -300);
        QTest::qWait(150);
        QCOMPARE(r.tciRequests(), (QStringList{"modulation:0,lsb;", "rx_filter_band:0,300,2700;"}));
        verifyTciClean(r.tci.received);
    }

    // The radio's AGC is published from its state, and a confirmed AGC request does not snap back.
    void agcFollowsTheRadio()
    {
        Session r(unlocked(), 300);
        QVERIFY(r.ready());
        r.backend.setSliceAgc(0, QStringLiteral("fast"), 0);
        r.sendState(QByteArray(unlocked()).replace("\"agc\":3", "\"agc\":2"));
        QTRY_COMPARE(r.sliceSpy.count(), 1);
        QCOMPARE(r.sliceSpy.first().at(1).value<SliceDelta>().agcMode.value_or(QString()), QStringLiteral("fast"));
        QTest::qWait(500);
        QCOMPARE(r.sliceSpy.count(), 1);
    }

    // 7. Keying sends nothing anywhere, in a radio that would accept control.
    // ---- M3: transmit ----

    // A key goes out once; the radio's own `tx 1` (not the request) makes it MOX. TX
    // audio is answered chrono by chrono, silence on underrun; the meters follow `t`;
    // an unkey goes out at once and the meters drop with the radio's `tx 0`.
    void keyConfirmedByTheRadio()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r));                              // only a paired client keys
        TxTestAuthority auth;
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QSignalSpy confirmSpy(&r.backend, &IRadioBackend::keyingStateConfirmed);
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        QSignalSpy meterSpy(&r.backend, &IRadioBackend::meterUpdate);

        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(r.tci.received.count(QStringLiteral("trx:0,true,tci;")), 1);
        QTest::qWait(100);
        QCOMPARE(moxCount(txSpy), 0);                          // asked is not keyed
        r.backend.setKeying(true, auth.operation);             // held: no second start
        r.tci.socket->sendTextMessage(QStringLiteral("trx:0,true;"));
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QTRY_COMPARE(moxCount(txSpy), 1);
        QVERIFY(lastMox(txSpy));
        QCOMPARE(confirmSpy.count(), 1);
        QVERIFY(confirmSpy.first().at(0).toBool());

        r.panel.socket->sendTextMessage(QStringLiteral("t 0.9 1.10 0.0"));
        QTRY_VERIFY(meterValue(meterSpy, "TX:FWDPWR") && std::abs(*meterValue(meterSpy, "TX:FWDPWR") - 0.9) < 1e-9);
        QVERIFY(meterValue(meterSpy, "TX:SWR") && std::abs(*meterValue(meterSpy, "TX:SWR") - 1.10) < 1e-9);
        QVERIFY(!meterValue(meterSpy, "TX:ALC"));

        // 512 samples of 0.5 in, one chrono out: exactly those samples.
        r.backend.submitTxAudio(int16Stereo(512, 16384), 24000, TxAudioSource::Microphone, auth.context);
        QCOMPARE(r.backend.finishTxAudio(auth.context), 22);   // 512 / 24 kHz, rounded up
        r.tci.socket->sendBinaryMessage(chronoFrame(512));
        QTRY_COMPARE(r.tci.binary.size(), 1);
        auto f = parseTciAudio(r.tci.binary.at(0));
        QVERIFY(f && f->header.type == 2 && f->header.length == 512 && f->samples.size() == 512);
        QVERIFY(std::abs(f->samples.front() - 0.5f) < 1e-6 && std::abs(f->samples.back() - 0.5f) < 1e-6);
        // Underrun: 300 buffered, 512 asked -> 300 of audio then silence, never a repeat.
        r.backend.submitTxAudio(int16Stereo(300, 16384), 24000, TxAudioSource::Microphone, auth.context);
        r.tci.socket->sendBinaryMessage(chronoFrame(512));
        QTRY_COMPARE(r.tci.binary.size(), 2);
        f = parseTciAudio(r.tci.binary.at(1));
        QVERIFY(f && f->samples.size() == 512);
        QVERIFY(std::abs(f->samples[299] - 0.5f) < 1e-6);
        QCOMPARE(f->samples[300], 0.0f);
        QCOMPARE(f->samples[511], 0.0f);
        // TX:MICPEAK: one reading per 4 chronos, the peak of what was SENT (0.5 -> -6.02 dBFS).
        QVERIFY(!meterValue(meterSpy, "TX:MICPEAK"));
        r.tci.socket->sendBinaryMessage(chronoFrame(512));
        r.tci.socket->sendBinaryMessage(chronoFrame(512));
        QTRY_COMPARE(r.tci.binary.size(), 4);
        QTRY_VERIFY(meterValue(meterSpy, "TX:MICPEAK"));
        QVERIFY(std::abs(*meterValue(meterSpy, "TX:MICPEAK") - 20.0 * std::log10(0.5)) < 1e-3);
        // Receive is muted while keyed: the radio's RX stream does not reach the speaker.
        QSignalSpy rxSpy(&r.backend, &IRadioBackend::audioFrameReady);
        r.tci.socket->sendBinaryMessage(audioFrame(1024));
        QTest::qWait(100);
        QCOMPARE(rxSpy.count(), 0);
        // A chrono with a payload, or in another format, is not answered.
        r.tci.socket->sendBinaryMessage(chronoFrame(512) + QByteArray(2048, '\0'));
        QTest::qWait(100);
        QCOMPARE(r.tci.binary.size(), 4);

        // Unkey: sent at once; audio and chronos after it go nowhere.
        r.backend.setKeying(false, auth.operation);
        QTRY_COMPARE(r.tci.received.count(QStringLiteral("trx:0,false;")), 1);
        r.backend.submitTxAudio(int16Stereo(512, 16384), 24000, TxAudioSource::Microphone, auth.context);
        QCOMPARE(r.backend.finishTxAudio(auth.context), 0);
        r.tci.socket->sendBinaryMessage(chronoFrame(512));
        r.tci.socket->sendTextMessage(QStringLiteral("trx:0,false;"));   // the radio's echo of our unkey
        r.panel.socket->sendTextMessage(QStringLiteral("tx 0"));
        QTRY_COMPARE(moxCount(txSpy), 2);
        QVERIFY(!lastMox(txSpy));
        QCOMPARE(*meterValue(meterSpy, "TX:FWDPWR"), 0.0);    // the meter drops with the TX
        QTest::qWait(100);
        QCOMPARE(r.tci.binary.size(), 4);
        QCOMPARE(*meterValue(meterSpy, "TX:MICPEAK"), -140.0);   // presentation ends at unkey
        // Back in receive (the radio's tx 0): receive audio flows again.
        r.tci.socket->sendBinaryMessage(audioFrame(1024));
        QTRY_VERIFY(rxSpy.count() >= 1);
        QCOMPARE(failSpy.count(), 0);                          // an operator unkey is no failure
        QCOMPARE(r.tci.received.count(QStringLiteral("trx:0,true,tci;")), 1);
    }

    // A refused start is told once and NOT retried (Constitution VI): the operator
    // keys again. No audio is taken for it.
    void refusedKeyIsReportedNotRetried()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r));                              // only a paired client keys
        TxTestAuthority auth;
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(r.tci.received.count(QStringLiteral("trx:0,true,tci;")), 1);
        r.tci.socket->sendTextMessage(QStringLiteral("trx:0,false;"));
        QTRY_COMPARE(failSpy.count(), 1);
        QVERIFY(failSpy.first().at(0).toString().contains(QLatin1String("refused")));
        r.backend.submitTxAudio(int16Stereo(512, 16384), 24000, TxAudioSource::Microphone, auth.context);
        QCOMPARE(r.backend.finishTxAudio(auth.context), 0);
        QTest::qWait(X6200Backend::kKeyConfirmMs + 500);      // past the confirm window too
        QCOMPARE(r.tci.received.count(QStringLiteral("trx:0,true,tci;")), 1);
        QCOMPARE(failSpy.count(), 1);
        QCOMPARE(moxCount(txSpy), 0);
        // The operator keys again: one new start.
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(r.tci.received.count(QStringLiteral("trx:0,true,tci;")), 2);
    }

    // No readback within kKeyConfirmMs: told once, and an unkey goes out in case it
    // keys late. Never a second start.
    void unconfirmedKeyIsWithdrawn()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r));                              // only a paired client keys
        TxTestAuthority auth;
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        r.backend.setKeying(true, auth.operation);
        QTest::qWait(X6200Backend::kKeyConfirmMs - 300);
        QCOMPARE(failSpy.count(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 1, 1500);
        QTRY_COMPARE(r.tci.received.count(QStringLiteral("trx:0,false;")), 1);
        QCOMPARE(r.tci.received.count(QStringLiteral("trx:0,true,tci;")), 1);
    }

    // The radio ends our transmission itself (no audio for 0.5 s, its 3-minute
    // limit): told once, whichever signal comes first; no restart.
    void radioEndedTransmissionIsReported()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r));                              // only a paired client keys
        TxTestAuthority auth;
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        r.backend.setKeying(true, auth.operation);
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QTRY_COMPARE(moxCount(txSpy), 1);
        r.panel.socket->sendTextMessage(QStringLiteral("tx 0"));
        r.tci.socket->sendTextMessage(QStringLiteral("trx:0,false;"));
        QTRY_COMPARE(moxCount(txSpy), 2);
        QTRY_COMPARE(failSpy.count(), 1);
        QVERIFY(failSpy.first().at(0).toString().contains(QLatin1String("ended")));
        QTest::qWait(150);
        QCOMPARE(failSpy.count(), 1);
        QCOMPARE(r.tci.received.count(QStringLiteral("trx:0,true,tci;")), 1);
        r.tci.socket->sendBinaryMessage(chronoFrame(512));
        QTest::qWait(100);
        QVERIFY(r.tci.binary.isEmpty());
    }

    // An unkey is never gated: with nothing keyed, in WFM, above 55 MHz. A key-on in a
    // receive-only mode or range sends nothing.
    void unkeyIsNeverGated()
    {
        {
            Session r(QByteArray(unlocked()).replace("\"mode\":3", "\"mode\":9"), 5000);   // WFM
            QVERIFY(r.ready());
            TxTestAuthority auth;
            r.backend.setKeying(true, auth.operation);
            r.backend.setKeying(false, auth.operation);
            QTRY_COMPARE(r.tci.received.count(QStringLiteral("trx:0,false;")), 1);
            QCOMPARE(r.tci.received.count(QStringLiteral("trx:0,true,tci;")), 0);
        }
        {
            Session r(QByteArray(unlocked()).replace("7074000", "100000000"), 5000);    // VHF, RX only
            QVERIFY(r.ready());
            TxTestAuthority auth;
            QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
            r.backend.setKeying(true, auth.operation);
            QCOMPARE(failSpy.count(), 1);
            r.backend.setKeying(false, auth.operation);
            QTRY_COMPARE(r.tci.received.count(QStringLiteral("trx:0,false;")), 1);
            QCOMPARE(r.tci.received.count(QStringLiteral("trx:0,true,tci;")), 0);
        }
    }

    // TX keyed at the radio (its PTT, its FT8 app) shows as MOX and is never answered
    // with audio or reported as a failure.
    void radioKeyedTransmitIsShownOnly()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        QSignalSpy meterSpy(&r.backend, &IRadioBackend::meterUpdate);
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QTRY_COMPARE(moxCount(txSpy), 1);
        r.panel.socket->sendTextMessage(QStringLiteral("t 4.8 1.30 0.0"));
        QTRY_VERIFY(meterValue(meterSpy, "TX:FWDPWR"));
        r.tci.socket->sendBinaryMessage(chronoFrame(512));
        r.tci.socket->sendTextMessage(QStringLiteral("trx:0,false;"));
        r.panel.socket->sendTextMessage(QStringLiteral("tx 0"));
        QTRY_COMPARE(moxCount(txSpy), 2);
        QTest::qWait(100);
        QVERIFY(r.tci.binary.isEmpty());
        QCOMPARE(failSpy.count(), 0);
        QVERIFY(r.tci.received.filter(QStringLiteral("trx")).isEmpty());
    }

    // Power: published from the Panel's `pwr` (as drive percent). Unpaired, a request
    // sends nothing and the radio's power is shown again (AetherSDR only listens).
    // Paired, it is TCI's `drive` in percent, confirmed by the watts the state then holds or
    // snapped back after the settle time.
    void powerIsPairedAndConfirmedByState()
    {
        Session r(unlocked(), 400);                            // kState: pwr 5.0 W
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QVERIFY(r.ready());
        QTRY_VERIFY(lastPower(txSpy) == 62);                   // (5.0 - 0.1) * 100 / 7.9
        txSpy.clear();
        r.backend.setTxPower(50);
        QTRY_COMPARE(lastPower(txSpy).value_or(-1), 62);       // the radio's, again
        QTest::qWait(100);
        QVERIFY(r.tciRequests().isEmpty());
        QVERIFY(panelCommands(r).isEmpty());

        QVERIFY(becomePaired(r));
        const int tenths = int(std::lround(wattsForDrive(50) * 10.0));
        const double watts = tenths / 10.0;
        txSpy.clear();
        r.backend.setTxPower(50);
        QTRY_COMPARE(r.tciRequests(), QStringList{QStringLiteral("drive:0,50;")});
        QTest::qWait(100);
        QVERIFY(!lastPower(txSpy));                            // asked is not set
        r.sendState(QByteArray(unlocked()).replace("\"pwr\":5.0", "\"pwr\":" + QByteArray::number(watts, 'f', 1)));
        QTRY_COMPARE(lastPower(txSpy).value_or(-1), driveForWatts(watts));
        // Not confirmed (on battery the radio stops at 5 W): back to the radio's value.
        txSpy.clear();
        r.backend.setTxPower(100);
        QTRY_COMPARE(r.tciRequests().count(QStringLiteral("drive:0,100;")), 1);
        QTest::qWait(200);
        QVERIFY(!lastPower(txSpy));
        QTRY_COMPARE_WITH_TIMEOUT(lastPower(txSpy).value_or(-1), driveForWatts(watts), 1500);
        // Unchanged: nothing sent. Out of range: clamped.
        const int before = r.tciRequests().size();
        r.backend.setTxPower(driveForWatts(watts));
        QTest::qWait(100);
        QCOMPARE(r.tciRequests().size(), before);
        r.backend.setTxPower(250);
        QTRY_COMPARE(r.tciRequests().count(QStringLiteral("drive:0,100;")), 2);
        QVERIFY(panelCommands(r).isEmpty());                   // never the Panel's `set pwr`
    }

    // The radio rounds the percent to tenths of a watt itself: a tenth either side of what
    // was asked confirms it, but the watts it had already do not.
    void powerConfirmedWithinTheRadiosRounding()
    {
        Session r(unlocked(), 5000);
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r));
        const auto state = [](double w) {
            return QByteArray(unlocked()).replace("\"pwr\":5.0", "\"pwr\":" + QByteArray::number(w, 'f', 1));
        };
        const int tenths = int(std::lround(wattsForDrive(50) * 10.0));
        txSpy.clear();
        r.backend.setTxPower(50);
        QTRY_COMPARE(r.tciRequests().size(), 1);
        r.sendState(state((tenths - 1) / 10.0));
        QTRY_COMPARE(lastPower(txSpy).value_or(-1), driveForWatts((tenths - 1) / 10.0));
        // One tenth up from there: the old watts are within a tenth too, and confirm nothing.
        txSpy.clear();
        r.backend.setTxPower(50);
        QTRY_COMPARE(r.tciRequests().size(), 2);
        r.sendState(state((tenths - 1) / 10.0).replace("\"nb\":0", "\"nb\":1"));
        QTest::qWait(150);
        QVERIFY(!lastPower(txSpy));
        r.sendState(state(tenths / 10.0));
        QTRY_COMPARE(lastPower(txSpy).value_or(-1), driveForWatts(tenths / 10.0));
    }

    // The model's typed routes: the power slider reaches the backend through
    // requestTransmitControl (not setTxPower), and the single slice is the TX slice.
    // Both were refused before, live: power never moved and a notice flashed at start.
    void modelRoutesReachTheRadio()
    {
        using TField = TransmitControlRequest::Field;
        using SField = SliceControlRequest::Field;
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r));                              // power is set only when paired
        QCOMPARE(r.backend.requestTransmitControl(TransmitControlRequest{TField::RfPower, 50}),
                 ReceiveDispatch::Dispatched);
        QTRY_COMPARE(r.tciRequests(), QStringList{QStringLiteral("drive:0,50;")});
        QCOMPARE(r.backend.requestTransmitControl(TransmitControlRequest{TField::TunePower, 10}),
                 ReceiveDispatch::Unsupported);
        QCOMPARE(r.backend.requestSliceControl(0, SliceControlRequest{SField::TxSlice, true}),
                 ReceiveDispatch::LocalOnly);
        QCOMPARE(r.backend.requestSliceControl(0, SliceControlRequest{SField::ActiveSlice, true}),
                 ReceiveDispatch::LocalOnly);
        QCOMPARE(r.backend.requestSliceControl(0, SliceControlRequest{SField::TxSlice, false}),
                 ReceiveDispatch::Unsupported);
        QCOMPARE(r.backend.requestSliceControl(1, SliceControlRequest{SField::TxSlice, true}),
                 ReceiveDispatch::Unsupported);
        QCOMPARE(r.tciRequests().size(), 1);                   // the slice answers sent nothing
        QVERIFY(panelCommands(r).isEmpty());
    }

    // Disconnect while keyed: the unkey goes out before audio_stop, and nothing is
    // emitted after disconnected().
    void disconnectWhileKeyedUnkeysFirst()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r));                              // only a paired client keys
        TxTestAuthority auth;
        r.backend.setKeying(true, auth.operation);
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QTRY_COMPARE(moxCount(txSpy), 1);
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        r.backend.disconnectRadio();
        QCOMPARE(r.disconnectedSpy.count(), 1);
        txSpy.clear();
        QTRY_VERIFY(r.tci.received.contains(QStringLiteral("audio_stop:0;")));
        const qsizetype unkey = r.tci.received.lastIndexOf(QStringLiteral("trx:0,false;"));
        QVERIFY(unkey >= 0 && unkey < r.tci.received.lastIndexOf(QStringLiteral("audio_stop:0;")));
        QTest::qWait(150);
        QCOMPARE(txSpy.count(), 0);
        QCOMPARE(failSpy.count(), 0);
    }

    // The buffer is bounded: the oldest audio goes, so latency stays at the cap.
    void txAudioBufferIsBounded()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r));                              // only a paired client keys
        TxTestAuthority auth;
        r.backend.setKeying(true, auth.operation);
        QByteArray ramp;                                        // sample i = i (as int16)
        for (int i = 0; i < 10000; ++i) {
            const qint16 v = static_cast<qint16>(i);
            ramp.append(reinterpret_cast<const char*>(&v), 2);
            ramp.append(reinterpret_cast<const char*>(&v), 2);
        }
        r.backend.submitTxAudio(ramp, 24000, TxAudioSource::Microphone, auth.context);
        QCOMPARE(r.backend.finishTxAudio(auth.context), 250);
        r.tci.socket->sendBinaryMessage(chronoFrame(512));
        QTRY_COMPARE(r.tci.binary.size(), 1);
        const auto f = parseTciAudio(r.tci.binary.at(0));
        QVERIFY(f && f->samples.size() == 512);
        QVERIFY(std::abs(f->samples[0] - 4000.0f / 32768.0f) < 1e-6);   // 10000 - 6000 dropped
        // The wrong rate is not taken (the seam is 24 kHz; no resampler here).
        r.backend.submitTxAudio(int16Stereo(480, 16384), 48000, TxAudioSource::Microphone, auth.context);
        QCOMPARE(r.backend.finishTxAudio(auth.context), 229);  // (6000 - 512) / 24 rounded up
        r.backend.setKeying(false, auth.operation);
    }

    // TUNE is not offered over TCI: told, nothing sent.
    void tuneIsRefused()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        TxTestAuthority auth;
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        r.backend.setTune(true, 10, auth.operation);
        QCOMPARE(failSpy.count(), 1);
        r.backend.setTune(false, 10, auth.operation);
        QTest::qWait(100);
        QVERIFY(r.tciRequests().isEmpty());
    }


    // ---- Zoom B (docs/x6200-zoom.md) ----

    void zoomCodecs()
    {
        QCOMPARE(panelSetZoomCommand(1), std::optional<QString>(QStringLiteral("set zoom 1")));
        QCOMPARE(panelSetZoomCommand(8), std::optional<QString>(QStringLiteral("set zoom 8")));
        for (int bad : {0, 3, 5, 16, -1}) { QVERIFY(!panelSetZoomCommand(bad)); }
        // Raw: 192 kHz over 2^dec, the decimation capped at zoom 4 (PSD_MAX_DEC = 3).
        QCOMPARE(x6200RadioSpanHz(1, true), 192000.0);
        QCOMPARE(x6200RadioSpanHz(2, true), 96000.0);
        QCOMPARE(x6200RadioSpanHz(4, true), 48000.0);
        QCOMPARE(x6200RadioSpanHz(8, true), 48000.0);
        QCOMPARE(x6200RadioSpanHz(1, false), 100000.0);
        QCOMPARE(x6200RadioSpanHz(8, false), 12500.0);
        // The narrowest span holding the view with a quarter again of room.
        QCOMPARE(x6200ZoomForView(150000.0, true), 1);
        QCOMPARE(x6200ZoomForView(76800.0, true), 2);       // 96 kHz holds it exactly
        QCOMPARE(x6200ZoomForView(76801.0, true), 1);
        QCOMPARE(x6200ZoomForView(20000.0, true), 4);       // never 8 on raw: no finer
        QCOMPARE(x6200ZoomForView(10000.0, false), 8);
        QCOMPARE(x6200ZoomForView(30000.0, false), 2);
        QCOMPARE(x6200ZoomForView(500000.0, false), 1);
        QCOMPARE(x6200ZoomForView(std::nan(""), false), 1);

        // A view's centre stays within (span - view) / 2 of the dial; no room, the dial.
        QCOMPARE(x6200ClampViewCentreHz(7079000.0, 7074000.0, 10000.0, 48000.0), 7079000.0);
        QCOMPARE(x6200ClampViewCentreHz(7200000.0, 7074000.0, 10000.0, 48000.0), 7093000.0);
        QCOMPARE(x6200ClampViewCentreHz(7000000.0, 7074000.0, 10000.0, 48000.0), 7055000.0);
        QCOMPARE(x6200ClampViewCentreHz(7080000.0, 7074000.0, 48000.0, 48000.0), 7074000.0);
        QCOMPARE(x6200ClampViewCentreHz(std::nan(""), 7074000.0, 10000.0, 48000.0), 7074000.0);

        // 10 bins of 1 kHz over 7.070..7.080 MHz, value = index.
        std::vector<float> bins(10);
        for (int i = 0; i < 10; ++i) { bins[std::size_t(i)] = float(i); }
        const auto same = cropSpectrumToView(bins, 7075000.0, 10000.0, 7075000.0, 10000.0, -130.0f);
        QCOMPARE(same, bins);
        const auto mid = cropSpectrumToView(bins, 7075000.0, 10000.0, 7075000.0, 4000.0, -130.0f);
        QCOMPARE(mid, (std::vector<float>{3.0f, 4.0f, 5.0f, 6.0f}));
        // Off-centre dial and a view wider than the source: the edges are the floor.
        const auto wide = cropSpectrumToView(bins, 7075000.0, 10000.0, 7072000.0, 10000.0, -130.0f);
        QCOMPARE(wide, (std::vector<float>{-130.0f, -130.0f, -130.0f, 0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}));
        QVERIFY(cropSpectrumToView({}, 7075000.0, 10000.0, 7075000.0, 4000.0, -130.0f).empty());
        QCOMPARE(cropSpectrumToView(bins, 7075000.0, 10000.0, 7075000.0, 1.0e9, -130.0f).size(), std::size_t(4096));
    }

    // Paired, stock spectrum (100 kHz / zoom, kState zoom 4 = 25 kHz over 1024 bins): a zoom
    // asks for a view width, the frames are cut to the view, the radio's zoom follows behind
    // it, a retune keeps the view, a centre alone (a drag) never retunes, and a view wider
    // than the radio's widest span is clamped. (Where a drag puts the view:
    // zoomViewMovesInsideTheRadioSpan.)
    void zoomViewOverThePanel()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        QTRY_COMPARE(r.panel.received.count(QStringLiteral("psd?")), 1);
        r.panel.socket->sendTextMessage(QStringLiteral("err unknown command psd?"));
        QSignalSpy spec(&r.backend, &IRadioBackend::spectrumFrameReady);
        QSignalSpy pan(&r.backend, &IRadioBackend::panCenterBandwidthChanged);
        const auto zoom = [&r](std::optional<double> centreMhz, std::optional<double> widthMhz) {
            PanGeometryRequest g;
            g.centerMhz = centreMhz;
            g.bandwidthMhz = widthMhz;
            return r.backend.requestPanDisplay(QStringLiteral("0"), QString(),
                                               PanDisplayRequest{PanDisplayField::Geometry, g});
        };
        const auto lastPan = [&pan] {
            return std::pair{pan.last().at(1).toDouble(), pan.last().at(2).toDouble()};
        };
        const auto lastBins = [&spec] {
            const QByteArray b = spec.last().at(1).toByteArray();
            return std::vector<float>(reinterpret_cast<const float*>(b.constData()),
                                      reinterpret_cast<const float*>(b.constData()) + b.size() / sizeof(float));
        };

        // Zoom in to 10 kHz around the dial.
        QCOMPARE(zoom(7.074, 0.010), ReceiveDispatch::Dispatched);
        QTRY_VERIFY(!pan.isEmpty());
        QVERIFY(std::abs(lastPan().first - 7.074) < 1e-9 && std::abs(lastPan().second - 0.010) < 1e-9);
        QTRY_COMPARE(r.panel.received.count(QStringLiteral("set zoom 8")), 1);   // 12.5 kHz holds it
        r.panel.socket->sendBinaryMessage(spectrumFrame(1024));
        QTRY_COMPARE(spec.count(), 1);
        QCOMPARE(lastBins().size(), std::size_t(410));   // 10 kHz of 25 kHz / 1024 bins

        // A retune keeps the view.
        r.sendState(QByteArray(unlocked()).replace("7074000", "7080000"));
        QTRY_VERIFY(std::abs(lastPan().first - 7.080) < 1e-9);
        QVERIFY(std::abs(lastPan().second - 0.010) < 1e-9);

        // A centre alone (a drag) does not retune: nothing goes to the radio.
        const int sets = r.panel.received.size();
        const int tunes = r.tciRequests().size();
        QCOMPARE(zoom(7.082, std::nullopt), ReceiveDispatch::Dispatched);
        QTest::qWait(100);
        QCOMPARE(r.panel.received.size(), sets);
        QCOMPARE(r.tciRequests().size(), tunes);

        // Wider than the radio's widest (100 kHz processed): clamped; the radio to zoom 1;
        // the frames at its current 25 kHz padded with the floor.
        QCOMPARE(zoom(7.080, 0.5), ReceiveDispatch::Dispatched);
        QTRY_VERIFY(std::abs(lastPan().second - 0.100) < 1e-9);
        QTRY_COMPARE(r.panel.received.count(QStringLiteral("set zoom 1")), 1);
        r.panel.socket->sendBinaryMessage(spectrumFrame(1024));
        QTRY_COMPARE(spec.count(), 2);
        const auto padded = lastBins();
        QCOMPARE(padded.size(), std::size_t(4096));
        QCOMPARE(padded.front(), -130.0f);
        QCOMPARE(padded[padded.size() / 2], -126.0f);
    }

    // Unpaired: the view still works on what the radio sends; the radio's zoom is not
    // touched. Raw spectrum: its widest span (192 kHz) becomes the zoom's limit.
    void zoomViewUnpairedAndRaw()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QSignalSpy limits(&r.backend, &IRadioBackend::panBandwidthLimitsChanged);
        QSignalSpy spec(&r.backend, &IRadioBackend::spectrumFrameReady);
        QTRY_COMPARE(r.panel.received.count(QStringLiteral("psd?")), 1);
        r.panel.socket->sendBinaryMessage(rawSpectrum(512, 7074000, 48000, 1, 0, -1000));
        QTRY_COMPARE(spec.count(), 1);
        QVERIFY(!limits.isEmpty());
        QVERIFY(std::abs(limits.last().at(1).toDouble() - 0.005) < 1e-9);
        QVERIFY(std::abs(limits.last().at(2).toDouble() - 0.192) < 1e-9);

        PanGeometryRequest g;
        g.centerMhz = 7.074;
        g.bandwidthMhz = 0.050;
        QCOMPARE(r.backend.requestPanDisplay(QStringLiteral("0"), QString(),
                                             PanDisplayRequest{PanDisplayField::Geometry, g}),
                 ReceiveDispatch::Dispatched);
        r.panel.socket->sendBinaryMessage(rawSpectrum(512, 7074000, 48000, 1, 0, -1000));
        QTRY_COMPARE(spec.count(), 2);
        QCOMPARE(spec.last().at(1).toByteArray().size(), qsizetype(533 * sizeof(float)));   // 50 kHz / 93.75 Hz
        QTest::qWait(100);
        for (const QString& t : r.panel.received) { QVERIFY2(!t.startsWith(QLatin1String("set zoom")), qPrintable(t)); }
    }

    // A drag (a centre alone) or a zoom anchored off the dial moves the view inside the
    // radio's span, never retunes, and is always answered with where the view is, the same
    // place included, so a widget that moved on its own is pulled to where the frames are
    // cut. (Paul, 2026-12-17: after a drag the trace sat 3.5 kHz off the waterfall, because
    // the frames were still cut around the dial.) Unzoomed there is no room: the dial.
    void zoomViewMovesInsideTheRadioSpan()
    {
        Session r(unlocked(), 5000);                           // kState: 7.074 MHz
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        QTRY_COMPARE(r.panel.received.count(QStringLiteral("psd?")), 1);
        QSignalSpy spec(&r.backend, &IRadioBackend::spectrumFrameReady);
        QSignalSpy pan(&r.backend, &IRadioBackend::panCenterBandwidthChanged);
        // Raw, 512 bins over 7.050..7.098 MHz (93.75 Hz each); a peak in bin 309, 7.079 MHz.
        const auto frame = [] { return rawSpectrum(512, 7074000, 48000, 1, 0, -1000, 0, 309, -500); };
        r.panel.socket->sendBinaryMessage(frame());
        QTRY_COMPARE(spec.count(), 1);
        const auto ask = [&r](std::optional<double> centreMhz, std::optional<double> widthMhz) {
            PanGeometryRequest g;
            g.centerMhz = centreMhz;
            g.bandwidthMhz = widthMhz;
            return r.backend.requestPanDisplay(QStringLiteral("0"), QString(),
                                               PanDisplayRequest{PanDisplayField::Geometry, g});
        };
        const auto centreIs = [&pan](double mhz) {
            return !pan.isEmpty() && std::abs(pan.last().at(1).toDouble() - mhz) < 1e-9;
        };
        const int tunes = r.tciRequests().size();

        // Unzoomed (the radio's whole 48 kHz): no room, a drag is answered with the dial.
        pan.clear();
        QCOMPARE(ask(7.080, std::nullopt), ReceiveDispatch::Dispatched);
        QTRY_VERIFY(centreIs(7.074));

        // Zoomed to 10 kHz, then dragged 5 kHz up: the view's centre, not the dial.
        QCOMPARE(ask(7.074, 0.010), ReceiveDispatch::Dispatched);
        pan.clear();
        QCOMPARE(ask(7.079, std::nullopt), ReceiveDispatch::Dispatched);
        QTRY_VERIFY(centreIs(7.079));
        QVERIFY(std::abs(pan.last().at(2).toDouble() - 0.010) < 1e-9);
        // The frames are cut around it: the 7.079 MHz peak in the middle of the view.
        r.panel.socket->sendBinaryMessage(frame());
        QTRY_COMPARE(spec.count(), 2);
        const QByteArray b = spec.last().at(1).toByteArray();
        const std::vector<float> bins(reinterpret_cast<const float*>(b.constData()),
                                      reinterpret_cast<const float*>(b.constData()) + b.size() / sizeof(float));
        QCOMPARE(bins.size(), std::size_t(107));               // 10 kHz / 93.75 Hz
        const auto peak = std::max_element(bins.cbegin(), bins.cend()) - bins.cbegin();
        QVERIFY2(std::abs(peak - 53) <= 1, qPrintable(QString::number(peak)));

        // Past the radio's span: kept inside it (48 kHz around the dial leaves 19 kHz).
        pan.clear();
        QCOMPARE(ask(7.200, std::nullopt), ReceiveDispatch::Dispatched);
        QTRY_VERIFY(centreIs(7.093));
        // The same place asked again is answered again: the widget's pull-back. Answered
        // after the request returns, not inside it: on Dispatched, RadioModel writes the
        // requested centre itself when the geometry did not move (as here, clamped to the
        // same place), and the answer must land after that write to undo it.
        pan.clear();
        QCOMPARE(ask(7.300, std::nullopt), ReceiveDispatch::Dispatched);
        QVERIFY(pan.isEmpty());
        QTRY_VERIFY(centreIs(7.093));

        // A zoom anchored off the dial takes its centre too, kept inside the span.
        pan.clear();
        QCOMPARE(ask(7.060, 0.020), ReceiveDispatch::Dispatched);
        QTRY_VERIFY(centreIs(7.060));
        QVERIFY(std::abs(pan.last().at(2).toDouble() - 0.020) < 1e-9);
        QCOMPARE(ask(7.090, std::nullopt), ReceiveDispatch::Dispatched);
        QTRY_VERIFY(centreIs(7.088));                          // (48 - 20) / 2 = 14 kHz of room

        // A tune inside the view leaves it still; one outside it puts the view on the dial.
        pan.clear();
        r.sendState(QByteArray(unlocked()).replace("7074000", "7080000"));
        QTRY_VERIFY(!pan.isEmpty());
        QVERIFY(centreIs(7.088));
        pan.clear();
        r.sendState(QByteArray(unlocked()).replace("7074000", "7150000"));
        QTRY_VERIFY(centreIs(7.150));

        // None of it retuned the radio.
        QCOMPARE(r.tciRequests().size(), tunes);
        for (const QString& t : r.panel.received) { QVERIFY2(!t.startsWith(QLatin1String("set freq")), qPrintable(t)); }
    }

    // ---- Raw spectrum (modified firmware, "psd?") vs the stock Panel spectrum ----

    // Stock firmware: "psd?" is asked, answered "err unknown command psd?", never asked again,
    // and the processed 0xFFFF spectrum is used exactly as before (100 kHz / zoom 4 = 25 kHz).
    void stockFirmwareKeepsTheProcessedSpectrum()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QTRY_COMPARE(r.panel.received.count(QStringLiteral("psd?")), 1);
        r.panel.socket->sendTextMessage(QStringLiteral("err unknown command psd?"));
        QSignalSpy spec(&r.backend, &IRadioBackend::spectrumFrameReady);
        QSignalSpy pan(&r.backend, &IRadioBackend::panCenterBandwidthChanged);
        r.panel.socket->sendBinaryMessage(spectrumFrame(1024));
        QTRY_COMPARE(spec.count(), 1);
        QCOMPARE(spec.first().at(1).toByteArray().size(), qsizetype(1024 * sizeof(float)));
        for (const auto& a : pan) { QVERIFY(std::abs(a.at(2).toDouble() - 0.025) < 1e-9); }
        // A raw frame arriving anyway (it cannot from stock firmware) is not used.
        r.panel.socket->sendBinaryMessage(rawSpectrum(512, 7074000, 48000, 1, 0, -1000));
        QTest::qWait(800);                    // past the retry time: still no second question
        QCOMPARE(spec.count(), 1);
        QCOMPARE(r.panel.received.count(QStringLiteral("psd?")), 1);
    }

    // Modified firmware: after the first answer the questions go on a clock, at most
    // kRawMaxInFlight unanswered; the raw frames are the spectrum
    // (512 base bins in dBm, the base's own span published as the pan width); the 0xFFFF frames
    // are ignored while they flow; a repeat, a settling frame, the X6100's kind and an off-centre
    // frame are not drawn; the preamp is taken off; "err psd: busy" and a lost answer are asked
    // again; when answers stop, the processed spectrum and its span come back.
    void modifiedFirmwareUsesTheRawSpectrum()
    {
        Session r(unlocked(), 5000);                            // kState: 7.074 MHz, zoom 4, pre 0
        QVERIFY(r.ready());
        QTRY_COMPARE(r.panel.received.count(QStringLiteral("psd?")), 1);
        QSignalSpy spec(&r.backend, &IRadioBackend::spectrumFrameReady);
        QSignalSpy pan(&r.backend, &IRadioBackend::panCenterBandwidthChanged);
        auto asked = [&] { return r.panel.received.count(QStringLiteral("psd?")); };
        auto lastBins = [&] {
            const QByteArray b = spec.last().at(1).toByteArray();
            return std::vector<float>(reinterpret_cast<const float*>(b.constData()),
                                      reinterpret_cast<const float*>(b.constData()) + b.size() / sizeof(float));
        };

        r.panel.socket->sendBinaryMessage(rawSpectrum(512, 7074000, 48000, 1, 0, -1000));
        QTRY_COMPARE(spec.count(), 1);
        QCOMPARE(lastBins().size(), std::size_t(512));
        QCOMPARE(lastBins().front(), -100.0f);
        QVERIFY(!pan.isEmpty() && std::abs(pan.last().at(2).toDouble() - 0.048) < 1e-9);
        QVERIFY(std::abs(pan.last().at(1).toDouble() - 7.074) < 1e-9);
        // The answer started the clock: three more questions, and no fourth while none is answered.
        QTRY_COMPARE_WITH_TIMEOUT(asked(), 1 + X6200Backend::kRawMaxInFlight, 300);
        QTest::qWait(150);
        QCOMPARE(asked(), 1 + X6200Backend::kRawMaxInFlight);
        // Each answer frees one place: one more question, not a burst (a settling frame:
        // an answer, not drawn).
        r.panel.socket->sendBinaryMessage(rawSpectrum(512, 7074000, 48000, 1, 0x01, -1000));
        QTRY_COMPARE_WITH_TIMEOUT(asked(), 2 + X6200Backend::kRawMaxInFlight, 300);
        QTest::qWait(150);
        QCOMPARE(asked(), 2 + X6200Backend::kRawMaxInFlight);

        // The same frame again (the radio had nothing newer) is not drawn twice.
        {
            const QByteArray f = rawSpectrum(512, 7074000, 48000, 1, 0, -900);
            r.panel.socket->sendBinaryMessage(f);
            QTRY_COMPARE(spec.count(), 2);
            r.panel.socket->sendBinaryMessage(f);
            QTest::qWait(150);
            QCOMPARE(spec.count(), 2);
            spec.removeLast();                 // the counts below start from one again
        }
        // While raw frames flow, the processed frames are not drawn.
        r.panel.socket->sendBinaryMessage(spectrumFrame(1024));
        QTest::qWait(100);
        QCOMPARE(spec.count(), 1);
        // Not drawn: settling, the X6100's kind, a centre away from the dial.
        r.panel.socket->sendBinaryMessage(rawSpectrum(512, 7074000, 48000, 1, 0x01, -1000));
        r.panel.socket->sendBinaryMessage(rawSpectrum(1024, 7074000, 25000, 2, 0, -1000));
        r.panel.socket->sendBinaryMessage(rawSpectrum(512, 7200000, 48000, 1, 0, -1000));
        QTest::qWait(150);
        QCOMPARE(spec.count(), 1);
        // No-data bins read as the pan floor; with the preamp on its gain comes off.
        r.panel.socket->sendBinaryMessage(rawSpectrum(512, 7074000, 48000, 1, 0, std::numeric_limits<qint16>::min()));
        QTRY_COMPARE(spec.count(), 2);
        QCOMPARE(lastBins().front(), -130.0f);
        r.sendState(QByteArray(unlocked()).replace("\"pre\":0", "\"pre\":1"));
        QTest::qWait(100);
        r.panel.socket->sendBinaryMessage(rawSpectrum(512, 7074000, 48000, 1, 0, -1000));
        QTRY_COMPARE(spec.count(), 3);
        QVERIFY(std::abs(lastBins().front() - (-100.0f - float(kPreampGainDb))) < 1e-4);

        // "busy" holds the questions a while, then one goes out; answers that never come
        // free their places after the retry time, and the clock fills them again.
        QTest::qWait(150);                     // the places the last answers freed are filled
        const qsizetype beforeBusy = asked();
        r.panel.socket->sendTextMessage(QStringLiteral("err psd: busy"));
        QTest::qWait(300);
        QCOMPARE(asked(), beforeBusy);
        QTRY_VERIFY_WITH_TIMEOUT(asked() > beforeBusy, 1000);       // then they resume
        // Nothing is answered from here: never more than kRawMaxInFlight in any 400 ms (lost
        // answers free their places only kRawRetryMs after the last question)...
        QTest::qWait(100);
        const qsizetype window = asked();
        QTest::qWait(400);
        QVERIFY(asked() - window <= X6200Backend::kRawMaxInFlight);
        // ...and then they are asked again.
        const qsizetype later = asked();
        QTRY_VERIFY_WITH_TIMEOUT(asked() > later, 1000);

        // Answers stop: after 1 s the processed spectrum and its span come back.
        QTest::qWait(1100);
        pan.clear();
        r.panel.socket->sendBinaryMessage(spectrumFrame(1024));
        QTRY_COMPARE(spec.count(), 4);
        QCOMPARE(lastBins().size(), std::size_t(1024));
        QVERIFY(!pan.isEmpty() && std::abs(pan.last().at(2).toDouble() - 0.025) < 1e-9);
    }

    // TEMPORARY (firmware PR demo): x6200 raw.set false stops the questions, drops answers
    // still on their way, and the very next processed frame is drawn with its own span;
    // raw.set true asks again at once and the raw frames are the spectrum again.
    void rawSpectrumSwitchedOffAndOn()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QTRY_COMPARE(r.panel.received.count(QStringLiteral("psd?")), 1);
        QSignalSpy spec(&r.backend, &IRadioBackend::spectrumFrameReady);
        QSignalSpy pan(&r.backend, &IRadioBackend::panCenterBandwidthChanged);
        auto asked = [&] { return r.panel.received.count(QStringLiteral("psd?")); };
        auto lastSize = [&] { return spec.last().at(1).toByteArray().size() / qsizetype(sizeof(float)); };
        r.panel.socket->sendBinaryMessage(rawSpectrum(512, 7074000, 48000, 1, 0, -1000));
        QTRY_COMPARE(spec.count(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(asked(), 1 + X6200Backend::kRawMaxInFlight, 300);

        r.backend.invokeExtension(QStringLiteral("x6200"), QStringLiteral("raw.set"), 0, false);
        const qsizetype off = asked();
        pan.clear();
        r.panel.socket->sendBinaryMessage(rawSpectrum(512, 7074000, 48000, 1, 0, -900));   // in flight
        r.panel.socket->sendBinaryMessage(spectrumFrame(1024));
        QTRY_COMPARE(spec.count(), 2);
        QCOMPARE(lastSize(), qsizetype(1024));
        QVERIFY(!pan.isEmpty() && std::abs(pan.last().at(2).toDouble() - 0.025) < 1e-9);
        QTest::qWait(700);                    // past the retry time: nothing asked
        QCOMPARE(asked(), off);
        QCOMPARE(spec.count(), 2);

        r.backend.invokeExtension(QStringLiteral("x6200"), QStringLiteral("raw.set"), 0, true);
        QTRY_VERIFY_WITH_TIMEOUT(asked() > off, 200);
        pan.clear();
        r.panel.socket->sendBinaryMessage(rawSpectrum(512, 7074000, 48000, 1, 0, -800));
        QTRY_COMPARE(spec.count(), 3);
        QCOMPARE(lastSize(), qsizetype(512));
        QVERIFY(!pan.isEmpty() && std::abs(pan.last().at(2).toDouble() - 0.048) < 1e-9);
        r.panel.socket->sendBinaryMessage(spectrumFrame(1024));         // processed: not drawn
        QTest::qWait(100);
        QCOMPARE(spec.count(), 3);
    }

    // A link too slow for TX audio (Paul's phone hotspot, 2026-12-18): the radio's asks for
    // audio falling kTxLinkLagMs behind real time unkey us with the reason; the radio still
    // on the air past kTxTailWarnMs after it is said; keying then waits, refused with the
    // reason, until the radio is back on receive and a ping comes back within kLinkOkRttMs.
    void slowLinkStopsTheTransmissionAndKeyingWaits()
    {
        Session r(unlocked(), 5000, {}, 300);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r));                              // only a paired client keys
        TxTestAuthority auth;
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        QSignalSpy warnSpy(&r.backend, &IRadioBackend::configurationWarning);
        const auto lastPing = [&r]() -> QString {
            for (qsizetype i = r.panel.received.size() - 1; i >= 0; --i) {
                if (r.panel.received.at(i).startsWith(QLatin1String("ping "))) {
                    return r.panel.received.at(i).mid(5);
                }
            }
            return {};
        };
        const auto keys = [&r] { return r.tci.received.count(QStringLiteral("trx:0,true,tci;")); };
        const auto pings = [&r] {
            return std::count_if(r.panel.received.cbegin(), r.panel.received.cend(),
                                 [](const QString& t) { return t.startsWith(QLatin1String("ping ")); });
        };

        // On time: asks every 21 ms keep it on the air.
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(keys(), 1);
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QElapsedTimer onTime;
        onTime.start();
        int sent = 0;
        while (onTime.elapsed() < 600) {
            // Paced by the clock, as the radio's are: never behind, however the waits fall.
            while (sent * 512 * 1000 / 24000 <= onTime.elapsed()) {
                r.tci.socket->sendBinaryMessage(chronoFrame(512));
                ++sent;
            }
            QTest::qWait(10);
        }
        QCOMPARE(failSpy.count(), 0);
        QCOMPARE(r.tci.received.count(QStringLiteral("trx:0,false;")), 0);
        // Then the asks stop arriving: unkeyed, with the reason, within the limit and a tick.
        QElapsedTimer late;
        late.start();
        QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 1, 1500);
        QVERIFY(late.elapsed() < 600);
        QVERIFY(failSpy.first().at(0).toString().contains(QLatin1String("behind")));
        QTRY_COMPARE(r.tci.received.count(QStringLiteral("trx:0,false;")), 1);
        // The radio comes back to receive 1.2 s after the unkey: said once.
        QTest::qWait(1200);
        r.panel.socket->sendTextMessage(QStringLiteral("tx 0"));
        QTRY_COMPARE(warnSpy.count(), 1);
        QVERIFY(warnSpy.first().at(0).toString().contains(QLatin1String("stayed on the air")));

        // Keying waits: refused with the reason, nothing sent.
        r.backend.setKeying(true, auth.operation);
        QCOMPARE(failSpy.count(), 2);
        QVERIFY(failSpy.last().at(0).toString().contains(QLatin1String("catching up")));
        QCOMPARE(keys(), 1);
        // A ping answered late does not end it...
        QTRY_VERIFY(!lastPing().isEmpty());
        QString seq = lastPing();
        QTest::qWait(X6200Backend::kLinkOkRttMs + 150);
        r.panel.socket->sendTextMessage(QStringLiteral("pong ") + seq);
        QTest::qWait(100);
        r.backend.setKeying(true, auth.operation);
        QCOMPARE(failSpy.count(), 3);
        QCOMPARE(keys(), 1);
        // ...one answered at once does: the ping the refused key just sent, once it is here.
        const auto before = pings();
        r.backend.setKeying(true, auth.operation);
        QCOMPARE(failSpy.count(), 4);
        QTRY_VERIFY(pings() > before);
        seq = lastPing();
        r.panel.socket->sendTextMessage(QStringLiteral("pong ") + seq);
        QTest::qWait(100);
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(keys(), 2);
        QCOMPARE(failSpy.count(), 4);
    }

    // A key the radio never confirms leaves the link to catch up as well (it may key late).
    void unconfirmedKeyWaitsForTheLink()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r));                              // only a paired client keys
        TxTestAuthority auth;
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 1, X6200Backend::kKeyConfirmMs + 1000);
        r.backend.setKeying(true, auth.operation);
        QCOMPARE(failSpy.count(), 2);
        QCOMPARE(r.tci.received.count(QStringLiteral("trx:0,true,tci;")), 1);
    }

    // The radio's own SWR protection ends a transmission and says so only on its screen:
    // our voice/data transmission ended after kSwrStopReadings readings in a row at
    // kSwrStopMin or more is told as that stop, with the reading. AetherSDR itself never
    // unkeys for SWR (Paul, 2026-12-18: the radio's protection, not a second watchdog).
    void radioSwrStopIsExplained()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r));                              // only a paired client keys
        TxTestAuthority auth;
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        const auto unkeys = [&r] { return r.tci.received.count(QStringLiteral("trx:0,false;")); };
        const auto t = [&r](const char* swr) {
            r.panel.socket->sendTextMessage(QStringLiteral("t 0.5 %1 0.0").arg(QLatin1String(swr)));
        };

        // The radio on the air for someone else (its mic PTT): nothing to say or stop.
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        t("5.00"); t("5.00"); t("5.00");
        r.panel.socket->sendTextMessage(QStringLiteral("tx 0"));
        QTest::qWait(150);
        QCOMPARE(failSpy.count(), 0);
        QCOMPARE(unkeys(), 0);

        // Ours at a high SWR: AetherSDR never unkeys for it (the radio's protection
        // does); the radio's end is told with the last reading.
        r.backend.setKeying(true, auth.operation);
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QTest::qWait(100);
        t("4.00"); t("4.00"); t("4.00"); t("4.20");
        QTest::qWait(150);
        QCOMPARE(failSpy.count(), 0);
        QCOMPARE(unkeys(), 0);
        r.panel.socket->sendTextMessage(QStringLiteral("tx 0"));
        QTRY_COMPARE(failSpy.count(), 1);
        QVERIFY(failSpy.last().at(0).toString().contains(QLatin1String("SWR at 4.2:1")));
        QVERIFY(failSpy.last().at(0).toString().contains(QLatin1String("SWR protection")));
        QCOMPARE(unkeys(), 0);

        // High, then a good reading, then only two high before the end: not an SWR stop
        // (the run is broken, and two are fewer than the radio's 300 ms).
        r.backend.setKeying(true, auth.operation);
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QTest::qWait(100);
        t("3.00"); t("3.00"); t("1.20"); t("2.00"); t("2.00");
        QTest::qWait(150);
        r.panel.socket->sendTextMessage(QStringLiteral("tx 0"));
        QTRY_COMPARE(failSpy.count(), 2);
        QVERIFY(!failSpy.last().at(0).toString().contains(QLatin1String("SWR at")));
        QVERIFY(failSpy.last().at(0).toString().contains(QLatin1String("ended the transmission")));

        // CW text at a high SWR: left to the radio, nothing stopped from here.
        r.sendState(QByteArray(unlocked()).replace("\"mode\":3", "\"mode\":4"));   // CW
        QTRY_VERIFY(r.backend.sendCwText(QStringLiteral("CQ"), auth.operation).isEmpty());
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QTest::qWait(100);
        t("4.00"); t("4.00"); t("4.00");
        QTest::qWait(150);
        QCOMPARE(failSpy.count(), 2);
        QVERIFY(!r.tci.received.contains(QStringLiteral("cw_macros_stop;")));
    }

    // A request pending at disconnect never speaks afterwards.
    void pendingRequestIsSilentAfterDisconnect()
    {
        Session r(unlocked(), 300);
        QVERIFY(r.ready());
        r.backend.setSliceFrequency(0, 7.080e6);
        r.backend.setSliceFrequency(0, 7.081e6);              // queued behind the window
        r.backend.disconnectRadio();
        QCOMPARE(r.disconnectedSpy.count(), 1);
        QTest::qWait(600);
        QCOMPARE(r.sliceSpy.count(), 0);
        r.backend.setSliceFrequency(0, 7.082e6);              // not connected: nothing
        QTest::qWait(100);
        QCOMPARE(r.sliceSpy.count(), 0);
        QVERIFY(r.tciRequests().size() <= 1);
    }

    // A radio that goes away is a connection error, then silence.
    void panelLossIsAnErrorThenSilence()
    {
        FakeRadio panel(QStringLiteral("fake-panel"));
        FakeRadio tci(QStringLiteral("fake-tci"));
        QVERIFY(panel.listening && tci.listening);
        panel.onConnect = [](QWebSocket* s) {
            s->sendTextMessage(QStringLiteral("hello OpenX6X00 - v0.3.14 1"));
            s->sendTextMessage(QStringLiteral("state ") + QString::fromUtf8(kState));
        };
        X6200Backend backend;
        QSignalSpy connectedSpy(&backend, &IRadioBackend::connected);
        QSignalSpy disconnectedSpy(&backend, &IRadioBackend::disconnected);
        QSignalSpy errorSpy(&backend, &IRadioBackend::connectionError);
        RadioConnectRequest req;
        req.host = QStringLiteral("127.0.0.1");
        req.params.insert(QStringLiteral("x6200.panelPort"), panel.port());
        req.params.insert(QStringLiteral("x6200.tciPort"), tci.port());
        backend.connectRadio(req);
        QTRY_COMPARE(connectedSpy.count(), 1);
        QTRY_VERIFY(panel.socket);
        panel.socket->close();
        QTRY_COMPARE(errorSpy.count(), 1);
        QCOMPARE(disconnectedSpy.count(), 1);
        QVERIFY(!backend.isConnected());
        QTest::qWait(200);
        QCOMPARE(errorSpy.count(), 1);
        QCOMPARE(disconnectedSpy.count(), 1);
    }

    // No hello and state: the radio is never confirmed, so connected() never fires.
    void unconfirmedRadioNeverConnects()
    {
        FakeRadio panel(QStringLiteral("fake-panel"));
        FakeRadio tci(QStringLiteral("fake-tci"));
        QVERIFY(panel.listening && tci.listening);
        panel.onConnect = [](QWebSocket* s) {
            s->sendTextMessage(QStringLiteral("hello OpenX6X00 - v0.3.14 1"));   // hello, but no state
        };
        X6200Backend backend;
        QSignalSpy connectedSpy(&backend, &IRadioBackend::connected);
        RadioConnectRequest req;
        req.host = QStringLiteral("127.0.0.1");
        req.params.insert(QStringLiteral("x6200.panelPort"), panel.port());
        req.params.insert(QStringLiteral("x6200.tciPort"), tci.port());
        backend.connectRadio(req);
        QTRY_VERIFY(panel.socket);
        QTest::qWait(300);
        QCOMPARE(connectedSpy.count(), 0);
        QVERIFY(!backend.isConnected());
        backend.disconnectRadio();
    }

    // ---- Panel whitelist (v2) ----

    void panelWhitelist()
    {
        const QString tok = kToken;
        for (const QString& ok : {QStringLiteral("screen 0"), QStringLiteral("panel 1"), QStringLiteral("ping 5"),
                                  QStringLiteral("auth ") + tok, QStringLiteral("pair?"),
                                  QStringLiteral("pair 123456 AetherSDR mac"), QStringLiteral("unpair"),
                                  QStringLiteral("control take"),
                                  QStringLiteral("set rfg 0"), QStringLiteral("set rfg 100"),
                                  QStringLiteral("set sql 55"), QStringLiteral("set pre 1"),
                                  QStringLiteral("set att 0"), QStringLiteral("set nb 1"),
                                  QStringLiteral("set nr 0"), QStringLiteral("tune 0"),
                                  QStringLiteral("tune 1 5"), QStringLiteral("tune 1 4294967295"),
                                  QStringLiteral("key ATU 1"), QStringLiteral("key ATU 0"),
                                  QStringLiteral("set atu 0"), QStringLiteral("set atu 1"),
                                  QStringLiteral("set lock 0"), QStringLiteral("set lock 1"),
                                  QStringLiteral("set zoom 1"), QStringLiteral("set zoom 2"),
                                  QStringLiteral("set zoom 4"), QStringLiteral("set zoom 8")}) {
            QVERIFY2(X6200PanelLink::isAllowedText(ok), qPrintable(ok));
            QVERIFY2(!X6200PanelLink::isAllowedText(ok + QLatin1Char('\n')), qPrintable(ok));
        }
        for (const QString& bad : {QStringLiteral("key POWER 1"), QStringLiteral("key LOCK 1"),
                                   QStringLiteral("key PTT 1 5"), QStringLiteral("key ATU 2"),
                                   QStringLiteral("key ATU 1 5"), QStringLiteral("key POWER 0"),
                                   QStringLiteral("knob main 1"), QStringLiteral("tune 1 0"),
                                   QStringLiteral("tune 1"), QStringLiteral("tune 1 05"),
                                   QStringLiteral("tune 2 5"), QStringLiteral("tune 1 x"),
                                   QStringLiteral("set band 1"), QStringLiteral("set vfo 1"),
                                   QStringLiteral("set lock 2"), QStringLiteral("set nr on"),
                                   QStringLiteral("set nr 2"), QStringLiteral("set att 01"),
                                   QStringLiteral("set rfg 101"), QStringLiteral("set rfg 007"),
                                   QStringLiteral("set sql -1"), QStringLiteral("set vol 50"),
                                   QStringLiteral("set zoom 3"), QStringLiteral("set zoom 0"),
                                   QStringLiteral("set zoom 16"), QStringLiteral("set zoom 44"),
                                   QStringLiteral("set atu 2"),
                                   // TCI carries these (Paul, 2026-12-27)
                                   QStringLiteral("set freq 7074000"), QStringLiteral("set mode 3"),
                                   QStringLiteral("set filter 300 2700"), QStringLiteral("set agc 2"),
                                   QStringLiteral("set pwr 10"), QStringLiteral("control release"),
                                   QStringLiteral("away"), QStringLiteral("revoke 0"), QStringLiteral("sessions"),
                                   QStringLiteral("auth ") + tok.left(31), QStringLiteral("auth ") + tok.toUpper(),
                                   QStringLiteral("pair 12345 x"), QStringLiteral("pair 123456"),
                                   QStringLiteral("set nb 1; key POWER 1")}) {
            QVERIFY2(!X6200PanelLink::isAllowedText(bad), qPrintable(bad));
        }
    }

    // A refused line is logged by its command word only: the argument (a token, a code)
    // never reaches the log, and nothing is sent on a link that is not open.
    void refusedPanelTextIsLoggedRedacted()
    {
        X6200PanelLink link;
        const QString secret = QStringLiteral("auth 0123456789ABCDEF0123456789ABCDEF");
        g_warnLog.clear();
        const QtMessageHandler previous = qInstallMessageHandler(captureWarnings);
        const bool sent = link.request(secret);
        qInstallMessageHandler(previous);
        QVERIFY(!sent);
        QVERIFY(!g_warnLog.isEmpty());
        for (const QString& line : std::as_const(g_warnLog)) {
            QVERIFY2(!line.contains(QLatin1String("0123456789")), qPrintable(line));
            QVERIFY2(!line.contains(QLatin1String("ABCDEF")), qPrintable(line));
        }
        QVERIFY(g_warnLog.first().contains(QLatin1String("auth")));
    }

    // ---- Pairing (v2) ----

    void savedTokenIsSentOnce()
    {
        Session r(unlocked(), 1500, kToken);
        // The hello comes late: no auth may precede it.
        r.panel.onConnect = [](QWebSocket* s) {
            s->sendTextMessage(QStringLiteral("state ") + QString::fromUtf8(unlocked()));
            QTimer::singleShot(400, s, [s] {
                s->sendTextMessage(QStringLiteral("hello OpenX6X00 - v0.3.14 1560037428"));
            });
        };
        QTRY_VERIFY(r.panel.socket && r.panel.received.contains(QStringLiteral("panel 1")));
        QTest::qWait(150);
        QVERIFY(!r.panel.received.contains(QStringLiteral("auth ") + kToken));
        QVERIFY(r.ready());
        QTRY_VERIFY(r.panel.received.contains(QStringLiteral("auth ") + kToken));
        QTest::qWait(200);
        QCOMPARE(r.panel.received.count(QStringLiteral("auth ") + kToken), 1);
        for (const QString& t : std::as_const(r.panel.received)) {
            QVERIFY2(t == QLatin1String("screen 0") || t == QLatin1String("panel 1") || t.startsWith(QLatin1String("ping "))
                         || t == QLatin1String("psd?") || t == QStringLiteral("auth ") + kToken, qPrintable(t));
        }
    }

    void noTokenNoAuth()
    {
        Session r(unlocked());
        QVERIFY(r.ready());
        QTest::qWait(250);
        for (const QString& t : std::as_const(r.panel.received)) {
            QVERIFY2(!t.startsWith(QLatin1String("auth")), qPrintable(t));
        }
    }

    void pairingFlow()
    {
        QVERIFY(!X6200Credentials::persistentStoreAvailable());   // never touch a real keychain
        Session r(unlocked());
        QVERIFY(r.ready());
        QSignalSpy resultSpy(&r.backend, &IRadioBackend::extensionResult);
        QSignalSpy errorSpy(&r.backend, &IRadioBackend::extensionError);
        QSignalSpy statusSpy(&r.backend, &IRadioBackend::extensionStatus);
        const QString ns = QStringLiteral("x6200");

        r.backend.invokeExtension(ns, QStringLiteral("pair.request"), 11);
        QTRY_VERIFY(r.panel.received.contains(QStringLiteral("pair?")));
        r.panel.socket->sendTextMessage(QStringLiteral("pairing code shown on the radio for 2 min"));
        QTRY_COMPARE(resultSpy.count(), 1);
        QCOMPARE(resultSpy.at(0).at(0).toULongLong(), quint64(11));
        QVERIFY(resultSpy.at(0).at(1).toMap().contains(QStringLiteral("message")));

        // A malformed code never leaves the machine.
        const QStringList before = panelCommands(r);
        r.backend.invokeExtension(ns, QStringLiteral("pair.complete"), 12, QStringLiteral("12a456"));
        QCOMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(0).toULongLong(), quint64(12));
        QTest::qWait(100);
        QCOMPARE(panelCommands(r), before);

        r.backend.invokeExtension(ns, QStringLiteral("pair.complete"), 13, QStringLiteral("123456"));
        QTRY_VERIFY(!panelCommands(r).filter(QRegularExpression(QStringLiteral("^pair 123456 "))).isEmpty());
        const QString sent = panelCommands(r).filter(QRegularExpression(QStringLiteral("^pair 123456 "))).first();
        QVERIFY2(X6200PanelLink::isAllowedText(sent), qPrintable(sent));
        QVERIFY(sent.startsWith(QStringLiteral("pair 123456 AetherSDR")));
        QVERIFY(!X6200Credentials::session(r.credentialId).has_value());   // not before the radio says so

        r.panel.socket->sendTextMessage(QStringLiteral("paired ") + kToken + QStringLiteral(" operate 1"));
        r.panel.socket->sendTextMessage(QStringLiteral("role operate 1 AetherSDR x"));
        r.panel.socket->sendTextMessage(QStringLiteral("ctl none 0"));
        QTRY_COMPARE(resultSpy.count(), 2);
        QCOMPARE(resultSpy.at(1).at(0).toULongLong(), quint64(13));
        const QVariantMap done = resultSpy.at(1).at(1).toMap();
        QCOMPARE(done.value(QStringLiteral("role")).toString(), QStringLiteral("operate"));
        QCOMPARE(done.value(QStringLiteral("transmit")).toBool(), true);
        QCOMPARE(done.value(QStringLiteral("persisted")).toBool(), false);
        QVERIFY(!done.contains(QStringLiteral("token")));
        QCOMPARE(X6200Credentials::session(r.credentialId).value_or(QString()), kToken);
        QTRY_VERIFY(!statusSpy.isEmpty()
                    && statusSpy.last().at(2).toMap().value(QStringLiteral("paired")).toBool());
        QCOMPARE(statusSpy.last().at(0).toString(), ns);
        QCOMPARE(statusSpy.last().at(1).toString(), QStringLiteral("pairing"));
        // The token never reaches a status map either.
        for (const QVariant& v : statusSpy.last().at(2).toMap()) { QVERIFY(v.toString() != kToken); }

        // One pairing step at a time.
        r.backend.invokeExtension(ns, QStringLiteral("pair.request"), 15);
        r.backend.invokeExtension(ns, QStringLiteral("pair.request"), 16);
        QCOMPARE(errorSpy.count(), 2);
        QCOMPARE(errorSpy.at(1).at(0).toULongLong(), quint64(16));
    }

    void pairingRefused()
    {
        Session r(unlocked());
        QVERIFY(r.ready());
        QSignalSpy resultSpy(&r.backend, &IRadioBackend::extensionResult);
        QSignalSpy errorSpy(&r.backend, &IRadioBackend::extensionError);
        r.backend.invokeExtension(QStringLiteral("x6200"), QStringLiteral("pair.complete"), 21, QStringLiteral("123456"));
        QTRY_VERIFY(!panelCommands(r).isEmpty());
        r.panel.socket->sendTextMessage(
            QStringLiteral("err pairing refused: wrong or expired code (press Pair for a new one)"));
        QTRY_COMPARE(errorSpy.count(), 1);
        QCOMPARE(errorSpy.at(0).at(0).toULongLong(), quint64(21));
        QCOMPARE(resultSpy.count(), 0);
        QVERIFY(!X6200Credentials::session(r.credentialId).has_value());
    }

    void revokedTokenWarnsOnce()
    {
        Session r(unlocked(), 1500, kToken);
        QVERIFY(r.ready());
        QTRY_VERIFY(r.panel.received.contains(QStringLiteral("auth ") + kToken));
        QVERIFY(becomePaired(r));
        QSignalSpy warnSpy(&r.backend, &IRadioBackend::configurationWarning);
        QSignalSpy resultSpy(&r.backend, &IRadioBackend::extensionResult);
        r.backend.invokeExtension(QStringLiteral("x6200"), QStringLiteral("status"), 30);
        QVERIFY(resultSpy.last().at(1).toMap().value(QStringLiteral("paired")).toBool());
        for (int i = 0; i < 2; ++i) {
            r.panel.socket->sendTextMessage(QStringLiteral("err unknown session: pair this browser again"));
        }
        QTRY_COMPARE(warnSpy.count(), 1);
        QTest::qWait(200);
        QCOMPARE(warnSpy.count(), 1);
        r.backend.invokeExtension(QStringLiteral("x6200"), QStringLiteral("status"), 31);
        QVERIFY(!resultSpy.last().at(1).toMap().value(QStringLiteral("paired")).toBool());
    }

    void pendingPairingFailsOnTeardown()
    {
        Session r(unlocked());
        QVERIFY(r.ready());
        QStringList order;
        connect(&r.backend, &IRadioBackend::extensionError, this, [&](quint64 id) { order << QStringLiteral("error%1").arg(id); });
        connect(&r.backend, &IRadioBackend::disconnected, this, [&] { order << QStringLiteral("disconnected"); });
        r.backend.invokeExtension(QStringLiteral("x6200"), QStringLiteral("pair.request"), 51);
        QTRY_VERIFY(r.panel.received.contains(QStringLiteral("pair?")));
        r.backend.disconnectRadio();
        QCOMPARE(order, (QStringList{QStringLiteral("error51"), QStringLiteral("disconnected")}));
        QTest::qWait(200);
        QCOMPARE(order.size(), 2);
    }

    void unpairWhenPaired()
    {
        Session r(unlocked(), 1500, kToken);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r));
        QVERIFY(X6200Credentials::session(r.credentialId).has_value());
        QSignalSpy resultSpy(&r.backend, &IRadioBackend::extensionResult);
        r.backend.invokeExtension(QStringLiteral("x6200"), QStringLiteral("unpair"), 41);
        QTRY_VERIFY(r.panel.received.contains(QStringLiteral("unpair")));
        QVERIFY(!X6200Credentials::session(r.credentialId).has_value());
        QCOMPARE(resultSpy.count(), 1);
        QVERIFY(resultSpy.at(0).at(1).toMap().value(QStringLiteral("radioTold")).toBool());
    }

    void unpairWhenNotPaired()
    {
        Session r(unlocked(), 1500, kToken);
        QVERIFY(r.ready());
        QTRY_VERIFY(r.panel.received.contains(QStringLiteral("auth ") + kToken));
        QSignalSpy resultSpy(&r.backend, &IRadioBackend::extensionResult);
        r.backend.invokeExtension(QStringLiteral("x6200"), QStringLiteral("unpair"), 42);
        QCOMPARE(resultSpy.count(), 1);
        QVERIFY(!resultSpy.at(0).at(1).toMap().value(QStringLiteral("radioTold")).toBool());
        QTest::qWait(150);
        QVERIFY(!r.panel.received.contains(QStringLiteral("unpair")));
        QVERIFY(!X6200Credentials::session(r.credentialId).has_value());   // forgotten here all the same
    }

    // ---- Control path (P2) ----

    // Unpaired, AetherSDR is a shortwave receiver (Paul, 2026-12-18): frequency, mode,
    // filter and AGC over TCI; no keying, CW text, RIT or power (greyed with the lock's
    // reason, which the capabilities carry).
    void unpairedControlStaysOnTci()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(!r.backend.capabilities().receiveControlsLockedReason.isEmpty());
        r.backend.setSliceFrequency(0, 7.080e6);
        QTRY_COMPARE(r.tciRequests(), QStringList{QStringLiteral("vfo:0,0,7080000;")});
        r.backend.setSliceMode(0, QStringLiteral("USB"));
        QTRY_VERIFY(r.tciRequests().contains(QStringLiteral("modulation:0,usb;")));
        r.backend.setSliceFilter(0, 300, 2700);
        QTRY_VERIFY(r.tciRequests().filter(QStringLiteral("rx_filter_band:0,")).size() == 1);
        r.backend.setSliceAgc(0, QStringLiteral("fast"), 50);
        QTRY_VERIFY(r.tciRequests().filter(QStringLiteral("agc_mode:0,")).size() == 1);
        const int tuned = r.tciRequests().size();

        TxTestAuthority auth;
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(failSpy.count(), 1);
        QVERIFY(failSpy.first().at(0).toString().contains(QLatin1String("pair")));
        r.sendState(QByteArray(unlocked()).replace("\"mode\":3", "\"mode\":4"));   // CW
        QTest::qWait(100);
        QVERIFY(r.backend.sendCwText(QStringLiteral("CQ"), auth.operation).contains(QLatin1String("pair")));
        QCOMPARE(r.backend.requestSliceControl(0, SliceControlRequest{SliceControlRequest::Field::Rit,
                                                                      IncrementalTuning{true, 500}}),
                 ReceiveDispatch::Unsupported);
        r.backend.setTxPower(50);
        QTest::qWait(150);
        QCOMPARE(r.tciRequests().size(), tuned);               // nothing more went out
        QVERIFY(panelCommands(r).isEmpty());
    }

    // Paired as unpaired: what TCI has a command for goes over TCI, and the Panel hears
    // nothing of it (no `control take` either: TCI takes control by itself).
    void pairedSettingsGoOverTci()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        QSignalSpy warn(&r.backend, &IRadioBackend::configurationWarning);
        r.backend.setSliceFrequency(0, 7.080e6);
        QTRY_VERIFY(r.tciRequests().contains(QStringLiteral("vfo:0,0,7080000;")));
        r.backend.setSliceMode(0, QStringLiteral("USB"));
        QTRY_VERIFY(r.tciRequests().contains(QStringLiteral("modulation:0,usb;")));
        r.backend.setSliceFilter(0, 300, 2700);
        QTRY_VERIFY(r.tciRequests().contains(QStringLiteral("rx_filter_band:0,300,2700;")));
        r.backend.setSliceAgc(0, QStringLiteral("fast"), 50);
        QTRY_VERIFY(r.tciRequests().contains(QStringLiteral("agc_mode:0,fast;")));
        r.backend.setTxPower(50);
        QTRY_VERIFY(r.tciRequests().contains(QStringLiteral("drive:0,50;")));
        QVERIFY(panelCommands(r).isEmpty());
        // Control going to our own TCI link is no news to the operator.
        QVERIFY(sendInfoLine(r, QStringLiteral("ctl tci 0")));
        QCOMPARE(warn.count(), 0);
    }

    // Our TCI setting moves control from our Panel session: the next Panel setting takes it
    // back first, before the radio has told of the move, right after an earlier take, and
    // however late the answers to either come.
    void aPanelSettingAfterATciOneTakesControlFirst()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        const auto takes = [&r] { return panelCommands(r).count(QStringLiteral("control take")); };
        r.backend.setPanRfGain(QStringLiteral("0"), 40);
        QTRY_VERIFY(panelCommands(r).contains(QStringLiteral("set rfg 40")));
        QCOMPARE(takes(), 0);                                  // control is ours
        r.backend.setSliceFrequency(0, 7.080e6);               // no `ctl` line follows yet
        r.backend.setPanPreamp(QStringLiteral("0"), 1);
        QTRY_VERIFY(panelCommands(r).contains(QStringLiteral("set pre 1")));
        QCOMPARE(takes(), 1);
        QVERIFY(panelCommands(r).indexOf(QStringLiteral("control take"))
                < panelCommands(r).indexOf(QStringLiteral("set pre 1")));
        // Again within the second, and the answer to the first take comes in between.
        r.backend.setSliceAgc(0, QStringLiteral("fast"), 0);
        QVERIFY(sendInfoLine(r, QStringLiteral("ctl browser AetherSDR test 1")));
        r.backend.setPanAttenuator(QStringLiteral("0"), 1);
        QTRY_VERIFY(panelCommands(r).contains(QStringLiteral("set att 1")));
        QCOMPARE(takes(), 2);
        // The radio tells of the TCI move only now: control is not ours, whatever was taken.
        QVERIFY(sendInfoLine(r, QStringLiteral("ctl tci 0")));
        SliceDspRequest nb;
        nb.feature = SliceDspRequest::Feature::Nb;
        nb.enabled = true;
        QCOMPARE(r.backend.requestSliceDsp(0, nb), ReceiveDispatch::Dispatched);
        QTRY_VERIFY(panelCommands(r).contains(QStringLiteral("set nb 1")));
        QCOMPARE(takes(), 3);
    }

    // On the air nothing is set over TCI, though the radio would take it from the client
    // that keyed: a tune would move the transmitter mid-over.
    void noTciSettingDuringOurOwnTransmission()
    {
        Session r(unlocked(), 5000);
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r));
        TxTestAuthority auth;
        r.backend.setKeying(true, auth.operation);
        QTRY_VERIFY(r.tciRequests().contains(QStringLiteral("trx:0,true,tci;")));
        const auto tryAll = [&r] {
            r.backend.setSliceFrequency(0, 7.080e6);
            r.backend.setSliceMode(0, QStringLiteral("USB"));
            r.backend.setSliceFilter(0, 300, 2700);
            r.backend.setSliceAgc(0, QStringLiteral("fast"), 0);
            r.backend.setTxPower(50);
        };
        tryAll();                                              // keyed, the radio's tx not told yet
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QTRY_VERIFY(lastMox(txSpy));
        tryAll();
        QTest::qWait(150);
        QCOMPARE(r.tciRequests(), QStringList{QStringLiteral("trx:0,true,tci;")});
    }

    // TCI clients set to Listen only at the radio: it answers with its own value and no
    // reason. The value comes back, and why is said once until a setting is taken again.
    void ignoredTciSettingsAreExplainedOnce()
    {
        Session r(unlocked(), 200);
        QVERIFY(r.ready());
        QSignalSpy warn(&r.backend, &IRadioBackend::configurationWarning);
        r.backend.setSliceFrequency(0, 7.080e6);
        QTRY_COMPARE(warn.count(), 1);
        QVERIFY(warn.first().at(0).toString().contains(QLatin1String("Operate")));
        const auto d = r.sliceSpy.last().at(1).value<SliceDelta>();
        QVERIFY(d.frequency && std::abs(*d.frequency - 7.074) < 1e-9);
        r.backend.setSliceMode(0, QStringLiteral("USB"));
        r.backend.setSliceAgc(0, QStringLiteral("fast"), 0);
        QTest::qWait(400);
        QCOMPARE(warn.count(), 1);
        r.backend.setSliceFrequency(0, 7.081e6);               // taken: a later refusal is news
        r.sendState(QByteArray(unlocked()).replace("7074000", "7081000"));
        QTest::qWait(300);
        QCOMPARE(warn.count(), 1);
        r.backend.setSliceFrequency(0, 7.082e6);
        QTRY_COMPARE(warn.count(), 2);
        // More power than the radio gives (battery) and a bounded filter are no refusal.
        r.sendState(QByteArray(unlocked()).replace("7074000", "7083000"));
        r.backend.setSliceFrequency(0, 7.083e6);
        QTest::qWait(300);
        QVERIFY(becomePaired(r));
        r.backend.setTxPower(100);
        r.backend.setSliceFilter(0, 300, 2700);
        QTest::qWait(400);
        QCOMPARE(warn.count(), 2);
    }

    // ---- P3: the receive front end ----

    // Declared so that RF gain has a home without freezing the span (AetherSDR's zoom
    // stays local and live), NB/NR/AGC show, ANF/notch/APF/RIT do not; unpaired, every
    // control is refused without a word to the radio and shows the radio's value again;
    // pairing lifts the lock, announced with capabilitiesChanged.
    void receiveControlsDeclaredAndLockedUntilPaired()
    {
        using F = ReceiveDspControl::Feature;
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        const RadioCapabilities caps = r.backend.capabilities();
        QVERIFY(caps.panDisplayControl && caps.panDisplayControl->supports(PanDisplayField::RfGain));
        // Zoom B: the view's width only; the centre is the dial.
        QVERIFY(caps.panDisplayControl->supports(PanDisplayField::Geometry));
        QVERIFY(caps.panDisplayControl->declaresSpan());
        QVERIFY(!caps.panDisplayControl->geometry.contains(PanGeometryComponent::Center));
        QVERIFY(caps.panDisplayControl->localSpan);
        QVERIFY(!spanFixedOnPan(true, true,
                                caps.panDisplayControl->declaresSpan() || caps.panDisplayControl->localSpan, false));
        QVERIFY(caps.hasRadioSideDsp && caps.receiveDspControl);
        for (const QString& mode : {QStringLiteral("USB"), QStringLiteral("DIGU"), QStringLiteral("CW")}) {
            QVERIFY(caps.receiveDspControl->supports(F::Nb, mode));
            QVERIFY(caps.receiveDspControl->supports(F::Nr, mode));
            QVERIFY(caps.receiveDspControl->supports(F::Agc, mode));
            QVERIFY(!caps.receiveDspControl->supports(F::Anf, mode));
            QVERIFY(caps.receiveDspControl->supports(F::Rit, mode));   // over TCI (section 10)
        }
        QVERIFY(!caps.receiveDspControl->takesLevel(F::Nb));    // on/off only: the level slider greys
        QVERIFY(!caps.receiveDspControl->takesLevel(F::Nr));
        QVERIFY(caps.receiveDspControl->takesLevel(F::Agc));
        QVERIFY(!caps.hasFmRepeaterOffset);                    // the controls sweep: no offset to set
        for (const auto control : {RadioCapabilities::OptionalControl::Xit,
                                   RadioCapabilities::OptionalControl::ClientTune,   // unpaired
                                   RadioCapabilities::OptionalControl::TunePower,
                                   RadioCapabilities::OptionalControl::SwrSweep,
                                   RadioCapabilities::OptionalControl::SpeechProcessor,
                                   RadioCapabilities::OptionalControl::CwTransmit,
                                   RadioCapabilities::OptionalControl::TransverterSetup,
                                   RadioCapabilities::OptionalControl::ReceiveSlices,
                                   RadioCapabilities::OptionalControl::TxSliceSelection,
                                   RadioCapabilities::OptionalControl::Profiles,
                                   RadioCapabilities::OptionalControl::AntennaSelection}) {
            QVERIFY(!caps.offers(control));
        }
        QVERIFY(!caps.canCreateSlices);
        QCOMPARE(caps.maxSlices, 1);
        QCOMPARE(caps.receiveControlsLockedReason, QStringLiteral("Pair with the radio to enable %1"));

        QSignalSpy gain(&r.backend, &IRadioBackend::panRfGainChanged);
        r.backend.setPanRfGain(QStringLiteral("0"), 80);
        QCOMPARE(gain.count(), 1);
        QCOMPARE(gain.first().at(1).toInt(), 63);              // the radio's, at once
        SliceDspRequest nr;
        nr.feature = SliceDspRequest::Feature::Nr;
        nr.enabled = true;
        QCOMPARE(r.backend.requestSliceDsp(0, nr), ReceiveDispatch::Unsupported);
        SliceSquelchRequest sql;
        sql.enabled = true;
        sql.level = 40;
        QCOMPARE(r.backend.requestSliceSquelch(0, sql), ReceiveDispatch::Unsupported);
        QTest::qWait(100);
        QVERIFY(panelCommands(r).isEmpty());

        QSignalSpy capsSpy(&r.backend, &IRadioBackend::capabilitiesChanged);
        QVERIFY(becomePaired(r));
        QCOMPARE(capsSpy.count(), 1);
        QVERIFY(r.backend.capabilities().receiveControlsLockedReason.isEmpty());
        // Paired: TUNE and the radio's ATU are offered; TUNE power and the sweep are not.
        QVERIFY(r.backend.capabilities().offers(RadioCapabilities::OptionalControl::ClientTune));
        QVERIFY(!r.backend.capabilities().offers(RadioCapabilities::OptionalControl::TunePower));
        QVERIFY(!r.backend.capabilities().offers(RadioCapabilities::OptionalControl::SwrSweep));
        QVERIFY(r.backend.capabilities().hasTuner && !r.backend.capabilities().hasTunerMemories);
        QVERIFY(sendInfoLine(r, QStringLiteral("role operate 1 AetherSDR test")));
        QCOMPARE(capsSpy.count(), 1);                          // announced once per change
    }

    // ---- Stage 3: TUNE and the radio's ATU over the Panel ----

    // TUNE is a lease: `tune 1 N` at once, the same line every second while held, the
    // radio's tune 1 lights it; a stop sends `tune 0` and the renewals end; the next
    // press has a new N; a tune the radio ends (tune 0) ends the renewals too.
    void tuneIsALeaseOverThePanel()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        TxTestAuthority auth;
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        const auto tuneLines = [&r] {
            QStringList out;
            for (const QString& c : panelCommands(r)) {
                if (c.startsWith(QLatin1String("tune"))) { out << c; }
            }
            return out;
        };
        const auto lastTune = [&txSpy]() -> std::optional<bool> {
            std::optional<bool> on;
            for (const auto& args : std::as_const(txSpy)) {
                if (const auto d = args.at(0).value<TransmitDelta>(); d.tune) { on = *d.tune; }
            }
            return on;
        };

        r.backend.setTune(true, 40, auth.operation);
        QTRY_COMPARE(tuneLines().size(), 1);
        const QString first = tuneLines().first();
        QVERIFY2(first.startsWith(QLatin1String("tune 1 ")) && first.mid(7).toUInt() > 0, qPrintable(first));
        r.backend.setTune(true, 40, auth.operation);           // held: no second press
        r.sendState(QByteArray(unlocked()).replace("\"tune\":0", "\"tune\":1"));
        QTRY_COMPARE(lastTune(), std::optional<bool>(true));
        QTRY_COMPARE_WITH_TIMEOUT(tuneLines().size(), 3, 2600);   // renewed every second
        for (const QString& line : tuneLines()) { QCOMPARE(line, first); }

        r.backend.setTune(false, 40, auth.operation);
        QTRY_COMPARE(tuneLines().last(), QStringLiteral("tune 0"));
        const qsizetype stopped = tuneLines().size();
        QTest::qWait(1300);
        QCOMPARE(tuneLines().size(), stopped);                  // no renewal after the stop
        r.sendState(unlocked());
        QTRY_COMPARE(lastTune(), std::optional<bool>(false));

        // The next press: a new number. Then the radio ends it (its time limit).
        r.backend.setTune(true, 40, auth.operation);
        QTRY_COMPARE(tuneLines().size(), stopped + 1);
        const QString second = tuneLines().last();
        QVERIFY2(second.mid(7).toUInt() > first.mid(7).toUInt(), qPrintable(second));
        r.sendState(QByteArray(unlocked()).replace("\"tune\":0", "\"tune\":1"));
        QTRY_COMPARE(lastTune(), std::optional<bool>(true));
        r.sendState(unlocked());
        QTRY_COMPARE(lastTune(), std::optional<bool>(false));
        const qsizetype ended = tuneLines().size();
        QTest::qWait(1300);
        QCOMPARE(tuneLines().size(), ended);                    // not renewed, not stopped again
        QCOMPARE(failSpy.count(), 0);
    }

    // A refused TUNE is reported and not renewed; one the radio never confirms is
    // stopped after kTuneConfirmMs; unpaired, nothing is sent.
    void tuneRefusedOrUnconfirmed()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        TxTestAuthority auth;
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        r.backend.setTune(true, 40, auth.operation);           // unpaired
        QCOMPARE(failSpy.count(), 1);
        QTest::qWait(100);
        QVERIFY(panelCommands(r).isEmpty());

        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        r.backend.setTune(true, 40, auth.operation);
        QTRY_COMPARE(panelCommands(r).size(), 1);
        r.panel.socket->sendTextMessage(QStringLiteral("err tune: no TX on this band"));
        QTRY_COMPARE(failSpy.count(), 2);
        QVERIFY(failSpy.last().at(0).toString().contains(QStringLiteral("no TX on this band")));
        QTest::qWait(1300);
        QCOMPARE(panelCommands(r).size(), 1);                   // not renewed

        r.backend.setTune(true, 40, auth.operation);
        QTRY_COMPARE(panelCommands(r).size(), 2);
        QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 3, X6200Backend::kTuneConfirmMs + 1000);
        QTRY_COMPARE(panelCommands(r).last(), QStringLiteral("tune 0"));   // the socket may lag the signal
    }

    // The renewal checks the coordinator each time: a cancelled transmission stops the
    // carrier at the next renewal, not at the radio's 3 s lease.
    void tuneStopsWhenTheTransmissionIsWithdrawn()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        TxTestAuthority auth;
        r.backend.setTune(true, 40, auth.operation);
        QTRY_COMPARE(panelCommands(r).size(), 1);
        r.sendState(QByteArray(unlocked()).replace("\"tune\":0", "\"tune\":1"));
        QVERIFY(auth.coordinator.cancel(auth.actor, auth.operation));
        QTRY_COMPARE_WITH_TIMEOUT(panelCommands(r).last(), QStringLiteral("tune 0"), 1600);
        QCOMPARE(panelCommands(r).size(), 2);                   // no renewal went out first
    }

    // The ATU cycle is a long press: `key ATU 1`, then `key ATU 0` no sooner than
    // kAtuHoldMs (a short press switches the ATU in or out of line). In progress until
    // the radio's TX for it ends; matched if the ATU is then in line. No stop exists.
    // A press the radio never answers with TX is reported after kAtuStartMs.
    void atuCycleIsALongPress()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        TxTestAuthority auth;
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        const auto lastStatus = [&txSpy] {
            QString status;
            for (const auto& args : std::as_const(txSpy)) {
                if (const auto d = args.at(0).value<TransmitDelta>(); d.atuStatusRaw) { status = *d.atuStatusRaw; }
            }
            return status;
        };

        QElapsedTimer held;
        held.start();
        r.backend.setAtu(true, auth.operation);
        QTRY_COMPARE(panelCommands(r), QStringList{QStringLiteral("key ATU 1")});
        QCOMPARE(lastStatus(), QStringLiteral("TUNE_IN_PROGRESS"));
        r.backend.setAtu(false, auth.operation);               // no stop: nothing sent
        QTRY_COMPARE_WITH_TIMEOUT(panelCommands(r).size(), 2, X6200Backend::kAtuHoldMs + 1000);
        QVERIFY2(held.elapsed() >= X6200Backend::kAtuHoldMs - 50, qPrintable(QString::number(held.elapsed())));
        QCOMPARE(panelCommands(r).last(), QStringLiteral("key ATU 0"));
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QTest::qWait(100);
        QCOMPARE(lastStatus(), QStringLiteral("TUNE_IN_PROGRESS"));
        r.panel.socket->sendTextMessage(QStringLiteral("tx 0"));
        QTRY_COMPARE(lastStatus(), QStringLiteral("TUNE_SUCCESSFUL"));
        QCOMPARE(failSpy.count(), 0);

        // Refused without a word: no TX for it.
        r.backend.setAtu(true, auth.operation);
        QTRY_COMPARE(panelCommands(r).size(), 3);
        QTRY_COMPARE_WITH_TIMEOUT(failSpy.count(), 1, X6200Backend::kAtuStartMs + 1000);
        QCOMPARE(lastStatus(), QStringLiteral("TUNE_ABORTED"));
        QCOMPARE(panelCommands(r).last(), QStringLiteral("key ATU 0"));   // released all the same

        // Idle, bypass is the ATU out of line (a setting, nothing keyed); the radio's
        // atu field is the status, whoever changes it.
        r.backend.setAtu(false, auth.operation);
        QTRY_COMPARE(panelCommands(r).last(), QStringLiteral("set atu 0"));
        r.sendState(QByteArray(unlocked()).replace("\"atu\":1", "\"atu\":0"));
        QTRY_COMPARE(lastStatus(), QStringLiteral("TUNE_BYPASS"));
        const qsizetype bypassed = panelCommands(r).size();
        r.backend.setAtu(false, auth.operation);               // already out: nothing sent
        QTest::qWait(100);
        QCOMPARE(panelCommands(r).size(), bypassed);
        r.sendState(unlocked());
        QTRY_COMPARE(lastStatus(), QStringLiteral("TUNE_OK"));
    }

    // The transmit frequency is published (the ATU button bypasses only a match made on
    // it), before the ATU status of the same state.
    void transmitFrequencyAndAtuStatusAtConnect()
    {
        Session r(unlocked(), 5000);
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QVERIFY(r.ready());
        int freqAt = -1, statusAt = -1;
        for (int i = 0; i < txSpy.count(); ++i) {
            const auto d = txSpy.at(i).at(0).value<TransmitDelta>();
            if (d.transmitFreq && freqAt < 0) {
                QCOMPARE(*d.transmitFreq, 7.074);
                freqAt = i;
            }
            if (d.atuStatusRaw && statusAt < 0) {
                QCOMPARE(*d.atuStatusRaw, QStringLiteral("TUNE_OK"));   // kState has atu 1
                statusAt = i;
            }
        }
        QVERIFY(freqAt >= 0 && statusAt > freqAt);
        QSignalSpy later(&r.backend, &IRadioBackend::transmitChanged);
        r.sendState(QByteArray(unlocked()).replace("7074000", "14074000"));
        QTRY_VERIFY(std::any_of(later.cbegin(), later.cend(), [](const QList<QVariant>& args) {
            const auto d = args.at(0).value<TransmitDelta>();
            return d.transmitFreq && *d.transmitFreq == 14.074;
        }));
    }

    // CW text codecs (docs section 11): only what the radio can key, TCI's stand-ins
    // for the separators, a length limit; the radio's end-of-session and speed lines.
    void cwTextCodecs()
    {
        const auto cmd = [](const QString& text) { return tciCwMacrosCommand(text).command; };
        QCOMPARE(cmd(QStringLiteral("cq test k5ptb")), QStringLiteral("cw_macros:0,cq test k5ptb;"));
        QCOMPARE(cmd(QStringLiteral("5NN, TU: 73;")), QStringLiteral("cw_macros:0,5NN~ TU^ 73*;"));
        QCOMPARE(cmd(QStringLiteral("? / = @ _ ! $ ' \" - .")),
                 QStringLiteral("cw_macros:0,? / = @ _ ! $ ' \" - .;"));
        QVERIFY(X6200TciLink::isAllowedText(*cmd(QStringLiteral("? / = @ _ ! $ ' \" - . , : ;"))));
        for (const QString& bad : {QString(), QStringLiteral("   "), QStringLiteral("AR+"),
                                   QStringLiteral("<SK>"), QStringLiteral("|AR|"), QStringLiteral("a\tb"),
                                   QStringLiteral("caf\u00e9"), QStringLiteral("(KN)"), QStringLiteral("~"),
                                   QStringLiteral("^"), QStringLiteral("*"), QString(kX6200CwTextMax + 1, u'E')}) {
            const TciCwText r = tciCwMacrosCommand(bad);
            QVERIFY2(!r.command && !r.rejection.isEmpty(), qPrintable(bad));
        }
        QVERIFY(cmd(QString(kX6200CwTextMax, u'E')));
        QVERIFY(X6200TciLink::isAllowedText(*cmd(QString(kX6200CwTextMax, u'E'))));
        QCOMPARE(tciCwMacrosCommand(QStringLiteral("AB(")).rejection,
                 QStringLiteral("the X6200 cannot key the character at position 3"));

        QVERIFY(parseTciCwMacrosEmpty(QStringLiteral("trx:0,false;cw_macros_empty:0;")));
        QVERIFY(!parseTciCwMacrosEmpty(QStringLiteral("cw_macros_empty:1;")));
        QVERIFY(!parseTciCwMacrosEmpty(QStringLiteral("cw_macros:0,E;")));
        QCOMPARE(parseTciCwSpeed(QStringLiteral("cw_macros_speed:25;")), std::optional<int>(25));
        QCOMPARE(parseTciCwSpeed(QStringLiteral("cw_keyer_speed:0,18;")), std::optional<int>(18));
        QCOMPARE(parseTciCwSpeed(QStringLiteral("cw_macros_speed:20;cw_keyer_speed:22;")), std::optional<int>(22));
        for (const char* bad : {"cw_macros_speed:4;", "cw_macros_speed:101;", "cw_macros_speed:x;",
                                "cw_macros_speed:1,20;", "cw_macros_speed:;", "cw_macros_speed;"}) {
            QVERIFY2(!parseTciCwSpeed(QString::fromLatin1(bad)), bad);
        }
    }

    // CW text end to end against the fake radio: refused outside CW, sent as cw_macros in
    // CW, more text follows within the radio's queue, the session ends with the radio's
    // cw_macros_empty, the radio's back-to-receive before that end is no failure, a
    // refusal is told, a stop goes out even when idle, and the radio's KEY Speed is
    // published. Nothing keys: the fake radio never transmits.
    void cwTextOverTci()
    {
        Session r(QByteArray(unlocked()).replace("\"mode\":3", "\"mode\":2"), 5000);   // USB
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        TxTestAuthority auth;
        QVERIFY(r.backend.capabilities().hasRadioSideCwKeyer);
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QSignalSpy warnSpy(&r.backend, &IRadioBackend::configurationWarning);
        const auto cwLines = [&r] {
            QStringList out;
            for (const QString& t : r.tciRequests()) {
                if (t.startsWith(QLatin1String("cw_macros"))) { out << t; }
            }
            return out;
        };
        // The backend's mode is the radio's last state: wait for it, then send ONCE
        // (a QTRY on sendCwText itself would send again on success).
        const auto modeIs = [&r](const char* mode) {
            for (auto it = r.sliceSpy.crbegin(); it != r.sliceSpy.crend(); ++it) {
                const auto d = it->at(1).value<SliceDelta>();
                if (d.mode) { return *d.mode == QLatin1String(mode); }
            }
            return false;
        };

        QCOMPARE(r.backend.sendCwText(QStringLiteral("CQ"), auth.operation),
                 QStringLiteral("the X6200 keys CW text only in CW or CW-R"));
        r.sendState(QByteArray(unlocked()).replace("\"mode\":3", "\"mode\":5"));   // CW-R
        QTRY_VERIFY(modeIs("CWL"));
        QVERIFY(r.backend.sendCwText(QStringLiteral("CQ"), auth.operation).isEmpty());
        QTRY_COMPARE(cwLines(), QStringList{QStringLiteral("cw_macros:0,CQ;")});
        QCOMPARE(r.backend.sendCwText(QStringLiteral("AR+"), auth.operation),
                 QStringLiteral("the X6200 cannot key the character at position 3"));
        r.sendState(QByteArray(unlocked()).replace("\"mode\":3", "\"mode\":4"));   // CW
        QTRY_VERIFY(modeIs("CW"));
        QVERIFY(r.backend.sendCwText(QStringLiteral("DE K5PTB"), auth.operation).isEmpty());
        QTRY_COMPARE(cwLines().size(), 2);
        // Live typing: a lone space keys nothing on the radio, so it goes with the next.
        QVERIFY(r.backend.sendCwText(QStringLiteral(" "), auth.operation).isEmpty());
        QTest::qWait(100);
        QCOMPARE(cwLines().size(), 2);
        QVERIFY(r.backend.sendCwText(QStringLiteral("K"), auth.operation).isEmpty());
        QTRY_COMPARE(cwLines().size(), 3);
        QCOMPARE(cwLines().last(), QStringLiteral("cw_macros:0, K;"));
        QVERIFY(sendInfoLine(r, QStringLiteral("ctl tci 0")));   // our CW borrows control
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QTRY_COMPARE(moxCount(txSpy), 1);
        // The radio's queue: beyond it the radio would drop the text with no answer.
        int sent = 2 + 8 + 2;
        while (sent + kX6200CwTextMax <= kX6200CwQueueMax) {
            QVERIFY(r.backend.sendCwText(QString(kX6200CwTextMax, u'E'), auth.operation).isEmpty());
            sent += kX6200CwTextMax;
        }
        QCOMPARE(r.backend.sendCwText(QString(kX6200CwTextMax, u'E'), auth.operation),
                 QStringLiteral("the X6200's CW buffer is full; send more once it has keyed this"));
        r.panel.socket->sendTextMessage(QStringLiteral("tx 0"));
        r.tci.socket->sendTextMessage(QStringLiteral("cw_macros_empty:0;"));
        // Full until the session ends; then this starts the next one (a QTRY may send it
        // twice, which the new session holds).
        QTRY_VERIFY(r.backend.sendCwText(QString(kX6200CwTextMax, u'E'), auth.operation).isEmpty());
        QCOMPARE(failSpy.count(), 0);
        QCOMPARE(warnSpy.count(), 0);

        // Keyed whole, the radio's back-to-receive (its trx:0,false to every client) first,
        // its cw_macros_empty after: no failure (Paul's live test, 2026-12-17: this order
        // read as "stopped" on almost every live-typed character).
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QTRY_COMPARE(moxCount(txSpy), 3);
        r.panel.socket->sendTextMessage(QStringLiteral("tx 0"));
        r.tci.socket->sendTextMessage(QStringLiteral("trx:0,false;"));
        QTest::qWait(X6200Backend::kCwRefusalWaitMs + 200);
        QCOMPARE(failSpy.count(), 0);
        r.tci.socket->sendTextMessage(QStringLiteral("cw_macros_empty:0;"));
        QTest::qWait(100);

        // Refused before keying: trx:0,false, no TX, no end.
        QVERIFY(r.backend.sendCwText(QStringLiteral("TEST"), auth.operation).isEmpty());
        r.tci.socket->sendTextMessage(QStringLiteral("trx:0,false;"));
        QTRY_COMPARE(failSpy.count(), 1);
        QVERIFY(failSpy.last().at(0).toString().startsWith(QLatin1String("The X6200 refused the CW text")));
        r.tci.socket->sendTextMessage(QStringLiteral("trx:0,false;"));   // nothing of ours now
        QTest::qWait(X6200Backend::kCwRefusalWaitMs + 200);
        QCOMPARE(failSpy.count(), 1);

        // A stop goes out whether or not anything plays.
        const int before = cwLines().size();
        r.backend.abortCwText(auth.operation);
        QTRY_COMPARE(cwLines().size(), before + 1);
        QCOMPARE(cwLines().last(), QStringLiteral("cw_macros_stop;"));

        // The radio's KEY Speed, read only.
        r.tci.socket->sendTextMessage(QStringLiteral("cw_macros_speed:23;"));
        QTRY_VERIFY(std::any_of(txSpy.cbegin(), txSpy.cend(), [](const QList<QVariant>& a) {
            const auto t = a.at(0).value<TransmitDelta>();
            return t.cwSpeed && *t.cwSpeed == 23;
        }));
        const QStringList requests = r.tciRequests();
        QVERIFY(!std::any_of(requests.cbegin(), requests.cend(),
                             [](const QString& t) { return t.startsWith(QLatin1String("cw_macros_speed")); }));

        // An operation whose coordinator is gone sends nothing.
        auto gone = std::make_unique<TxTestAuthority>();
        const TxCoordinator::Operation stale = gone->operation;
        gone.reset();
        const int lines = cwLines().size();
        QCOMPARE(r.backend.sendCwText(QStringLiteral("CQ"), stale),
                 QStringLiteral("transmit operation is no longer admitted"));
        QTest::qWait(100);
        QCOMPARE(cwLines().size(), lines);
    }

    // Live typing, a character a session: one sent while the radio is still on the air
    // from the one before is not refused by that earlier one's back-to-receive, even when
    // the radio is slow to key again; a TX that keyed is never told as a failure; and a
    // session whose cw_macros_empty is lost ends once the radio has been on receive for
    // two settle times (here 2 x 400 ms), so the queue count does not stay full.
    void cwTextLiveTypingAndALostEnd()
    {
        Session r(QByteArray(unlocked()).replace("\"mode\":3", "\"mode\":4"), 400);   // CW
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        TxTestAuthority auth;
        QSignalSpy failSpy(&r.backend, &IRadioBackend::transmitFailed);
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QVERIFY(r.backend.sendCwText(QStringLiteral("E"), auth.operation).isEmpty());
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QTRY_COMPARE(moxCount(txSpy), 1);
        r.tci.socket->sendTextMessage(QStringLiteral("cw_macros_empty:0;"));   // E went
        QTest::qWait(100);
        // The next character while the radio still hangs on the air from E.
        QVERIFY(r.backend.sendCwText(QStringLiteral("T"), auth.operation).isEmpty());
        r.panel.socket->sendTextMessage(QStringLiteral("tx 0"));
        r.tci.socket->sendTextMessage(QStringLiteral("trx:0,false;"));         // E's unkey
        QTest::qWait(X6200Backend::kCwRefusalWaitMs + 100);                   // slow to key T
        QCOMPARE(failSpy.count(), 0);
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        r.panel.socket->sendTextMessage(QStringLiteral("tx 0"));
        r.tci.socket->sendTextMessage(QStringLiteral("cw_macros_empty:0;"));
        QTest::qWait(100);
        // The next character with the radio on receive, and T's unkey arriving late, after
        // it: the radio keys the character, so no refusal.
        QVERIFY(r.backend.sendCwText(QStringLiteral("A"), auth.operation).isEmpty());
        r.tci.socket->sendTextMessage(QStringLiteral("trx:0,false;"));         // T's, late
        QTest::qWait(100);
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        r.panel.socket->sendTextMessage(QStringLiteral("tx 0"));
        r.tci.socket->sendTextMessage(QStringLiteral("trx:0,false;"));
        r.tci.socket->sendTextMessage(QStringLiteral("cw_macros_empty:0;"));
        QTest::qWait(X6200Backend::kCwRefusalWaitMs + 200);
        QCOMPARE(failSpy.count(), 0);

        // A session filled to the radio's queue whose end never comes.
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QTest::qWait(100);
        for (int sent = 0; sent + kX6200CwTextMax <= kX6200CwQueueMax; sent += kX6200CwTextMax) {
            QVERIFY(r.backend.sendCwText(QString(kX6200CwTextMax, u'E'), auth.operation).isEmpty());
        }
        QCOMPARE(r.backend.sendCwText(QString(kX6200CwTextMax, u'E'), auth.operation),
                 QStringLiteral("the X6200's CW buffer is full; send more once it has keyed this"));
        r.panel.socket->sendTextMessage(QStringLiteral("tx 0"));
        QTest::qWait(300);                                                   // not yet
        QVERIFY(!r.backend.sendCwText(QString(kX6200CwTextMax, u'E'), auth.operation).isEmpty());
        QTRY_VERIFY(r.backend.sendCwText(QString(kX6200CwTextMax, u'E'), auth.operation).isEmpty());
        QCOMPARE(failSpy.count(), 0);
    }

    // RIT over TCI: AetherSDR's on/off and offset become the radio's one offset (0 = off),
    // clamped to +-1500 Hz, coalesced during a drag, published when the radio's rit_offset
    // shows it; a change at the radio is published; a refused change snaps back after the
    // settle time; our own change moving control to TCI is not reported as control lost.
    // AetherSDR shows the radio's value exactly (Paul, 2026-12-17): off is off at 0, an
    // offset moved while off turns RIT on at it, On brings back the last offset in use.
    void ritOverTci()
    {
        Session r(unlocked(), 400);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        r.tci.socket->sendTextMessage(QStringLiteral("rit_offset:0,0;"));   // the greeting
        QSignalSpy warnSpy(&r.backend, &IRadioBackend::configurationWarning);
        r.sliceSpy.clear();
        using Field = SliceControlRequest::Field;
        const auto rit = [&r](bool on, int hz) {
            return r.backend.requestSliceControl(0, SliceControlRequest{Field::Rit, IncrementalTuning{on, hz}});
        };
        const auto lastRit = [&r]() -> std::optional<std::pair<bool, int>> {
            std::optional<std::pair<bool, int>> out;
            for (const auto& a : std::as_const(r.sliceSpy)) {
                const auto d = a.at(1).value<SliceDelta>();
                if (d.ritOn && d.ritFreq) { out = std::pair{*d.ritOn, *d.ritFreq}; }
            }
            return out;
        };
        const auto ritLines = [&r] {
            QStringList out;
            for (const QString& t : r.tciRequests()) {
                if (t.startsWith(QLatin1String("rit_offset"))) { out << t; }
            }
            return out;
        };

        // On with no offset ever used: the radio cannot be on at 0, so off, sent nothing.
        QTest::qWait(50);
        QCOMPARE(rit(true, 0), ReceiveDispatch::Dispatched);
        QCOMPARE(lastRit(), (std::optional<std::pair<bool, int>>{{false, 0}}));
        r.sliceSpy.clear();

        QCOMPARE(rit(true, 200), ReceiveDispatch::Dispatched);
        QTRY_COMPARE(ritLines(), QStringList{QStringLiteral("rit_offset:0,200;")});
        QTest::qWait(100);
        QVERIFY(!lastRit());                                   // asked is not set
        r.tci.socket->sendTextMessage(QStringLiteral("rit_offset:0,200;"));
        QTRY_COMPARE(lastRit(), (std::optional<std::pair<bool, int>>{{true, 200}}));
        QVERIFY(sendInfoLine(r, QStringLiteral("ctl tci 0")));   // our own: not reported
        QCOMPARE(warnSpy.count(), 0);

        // A drag: the first value at once, then only the latest per window.
        for (int hz : {210, 220, 230}) { QCOMPARE(rit(true, hz), ReceiveDispatch::Dispatched); }
        QTRY_COMPARE(ritLines().size(), 3);
        QTest::qWait(150);
        QCOMPARE(ritLines().mid(1), (QStringList{QStringLiteral("rit_offset:0,210;"),
                                                QStringLiteral("rit_offset:0,230;")}));
        r.tci.socket->sendTextMessage(QStringLiteral("rit_offset:0,210;"));   // on its way: held
        r.tci.socket->sendTextMessage(QStringLiteral("rit_offset:0,230;"));
        QTRY_COMPARE(lastRit(), (std::optional<std::pair<bool, int>>{{true, 230}}));

        // Off: 0 on the radio, and off at 0 here, at once.
        QCOMPARE(rit(false, 230), ReceiveDispatch::Dispatched);
        QCOMPARE(lastRit(), (std::optional<std::pair<bool, int>>{{false, 0}}));
        QTRY_COMPARE(ritLines().last(), QStringLiteral("rit_offset:0,0;"));
        r.tci.socket->sendTextMessage(QStringLiteral("rit_offset:0,0;"));
        QTest::qWait(50);
        QCOMPARE(lastRit(), (std::optional<std::pair<bool, int>>{{false, 0}}));

        // On (AetherSDR sends its offset, 0 while off): the last offset in use comes back.
        QTest::qWait(100);
        QCOMPARE(rit(true, 0), ReceiveDispatch::Dispatched);
        QCOMPARE(lastRit(), (std::optional<std::pair<bool, int>>{{true, 230}}));
        QTRY_COMPARE(ritLines().last(), QStringLiteral("rit_offset:0,230;"));
        r.tci.socket->sendTextMessage(QStringLiteral("rit_offset:0,230;"));

        // Turned to 0 at the radio: off at 0, as the radio shows it.
        r.tci.socket->sendTextMessage(QStringLiteral("rit_offset:0,0;"));
        QTRY_COMPARE(lastRit(), (std::optional<std::pair<bool, int>>{{false, 0}}));

        // An offset moved while off turns RIT on at it, as the radio's RIT knob does.
        QTest::qWait(100);
        QCOMPARE(rit(false, 150), ReceiveDispatch::Dispatched);
        QCOMPARE(lastRit(), (std::optional<std::pair<bool, int>>{{true, 150}}));
        QTRY_COMPARE(ritLines().last(), QStringLiteral("rit_offset:0,150;"));
        r.tci.socket->sendTextMessage(QStringLiteral("rit_offset:0,150;"));
        // Moved on, the GUI not yet caught up (still asking with off): still the offset.
        QCOMPARE(rit(false, 160), ReceiveDispatch::Dispatched);
        QCOMPARE(lastRit(), (std::optional<std::pair<bool, int>>{{true, 160}}));
        QTRY_COMPARE(ritLines().last(), QStringLiteral("rit_offset:0,160;"));
        r.tci.socket->sendTextMessage(QStringLiteral("rit_offset:0,160;"));

        // Clamped to the radio's range.
        QTest::qWait(100);
        QCOMPARE(rit(true, 5000), ReceiveDispatch::Dispatched);
        QTRY_COMPARE(ritLines().last(), QStringLiteral("rit_offset:0,1500;"));
        r.tci.socket->sendTextMessage(QStringLiteral("rit_offset:0,1500;"));
        QTRY_COMPARE(lastRit(), (std::optional<std::pair<bool, int>>{{true, 1500}}));

        // Changed at the radio: published.
        r.tci.socket->sendTextMessage(QStringLiteral("rit_offset:0,-300;"));
        QTRY_COMPARE(lastRit(), (std::optional<std::pair<bool, int>>{{true, -300}}));

        // Refused (the radio answers with its value as it is): back after the settle.
        QTest::qWait(100);
        r.sliceSpy.clear();
        QCOMPARE(rit(true, 100), ReceiveDispatch::Dispatched);
        QTRY_COMPARE(ritLines().last(), QStringLiteral("rit_offset:0,100;"));
        r.tci.socket->sendTextMessage(QStringLiteral("rit_offset:0,-300;"));
        QTest::qWait(150);
        QVERIFY(!lastRit());
        QTRY_COMPARE_WITH_TIMEOUT(lastRit(), (std::optional<std::pair<bool, int>>{{true, -300}}), 1500);
    }

    // Paired: each control goes out as its `set`, is held until a state shows it, then
    // published; one not confirmed snaps back to the radio's value; a change made at the
    // radio is published; a slider drag is coalesced; what the Panel cannot do is refused.
    void receiveControlsGoOverThePanel()
    {
        Session r(unlocked(), 400);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        QSignalSpy gain(&r.backend, &IRadioBackend::panRfGainChanged);
        QSignalSpy pre(&r.backend, &IRadioBackend::panPreampChanged);
        QSignalSpy att(&r.backend, &IRadioBackend::panAttenuatorChanged);
        r.sliceSpy.clear();

        r.backend.setPanPreamp(QStringLiteral("0"), 1);
        r.backend.setPanAttenuator(QStringLiteral("0"), 1);
        SliceDspRequest nb;
        nb.feature = SliceDspRequest::Feature::Nb;
        nb.enabled = true;
        QCOMPARE(r.backend.requestSliceDsp(0, nb), ReceiveDispatch::Dispatched);
        SliceDspRequest nr = nb;
        nr.feature = SliceDspRequest::Feature::Nr;
        QCOMPARE(r.backend.requestSliceDsp(0, nr), ReceiveDispatch::Dispatched);
        SliceSquelchRequest sql;
        sql.enabled = true;
        sql.level = 40;
        QCOMPARE(r.backend.requestSliceSquelch(0, sql), ReceiveDispatch::Dispatched);
        QTRY_COMPARE(panelCommands(r), (QStringList{QStringLiteral("set pre 1"), QStringLiteral("set att 1"),
                                                    QStringLiteral("set nb 1"), QStringLiteral("set nr 1"),
                                                    QStringLiteral("set sql 40")}));
        QTest::qWait(100);
        QCOMPARE(pre.count() + att.count() + r.sliceSpy.count(), 0);   // asked is not set

        QByteArray s = unlocked();
        s.replace("\"pre\":0", "\"pre\":1").replace("\"att\":0", "\"att\":1")
         .replace("\"nb\":0", "\"nb\":1").replace("\"nr\":0", "\"nr\":1").replace("\"sql\":0", "\"sql\":40");
        r.sendState(s);
        QTRY_COMPARE(pre.count(), 1);
        QCOMPARE(pre.last().at(1).toInt(), 1);
        QTRY_COMPARE(att.count(), 1);
        QCOMPARE(att.last().at(1).toInt(), 1);
        bool nbOn = false, nrOn = false, sqlAt40 = false;
        for (const auto& args : std::as_const(r.sliceSpy)) {
            const auto d = args.at(1).value<SliceDelta>();
            nbOn = nbOn || d.nb.value_or(false);
            nrOn = nrOn || d.nr.value_or(false);
            sqlAt40 = sqlAt40 || (d.squelchOn.value_or(false) && d.squelchLevel.value_or(-1) == 40);
        }
        QVERIFY(nbOn && nrOn && sqlAt40);

        // Squelch off is 0, and so is on at level 0 (open; never the radio's SQL 1, which
        // closes on a weak band). On at 0 reads back on at 0 until
        // the radio shows a level; an off carries no level, so the slice keeps its own.
        sql.enabled = false;
        QCOMPARE(r.backend.requestSliceSquelch(0, sql), ReceiveDispatch::Dispatched);
        QTRY_VERIFY(panelCommands(r).contains(QStringLiteral("set sql 0")));
        r.sendState(s.replace("\"sql\":40", "\"sql\":0"));
        auto lastSql = [&]() -> std::pair<std::optional<bool>, std::optional<int>> {
            for (qsizetype i = r.sliceSpy.size() - 1; i >= 0; --i) {
                const auto d = r.sliceSpy.at(i).at(1).value<SliceDelta>();
                if (d.squelchOn) { return {d.squelchOn, d.squelchLevel}; }
            }
            return {};
        };
        QTRY_COMPARE(lastSql().first, std::optional<bool>(false));
        // Off -> on at 0 with the radio already at 0: nothing to send, shown at once.
        r.sliceSpy.clear();
        qsizetype sent = panelCommands(r).size();
        sql.enabled = true;
        sql.level = 0;
        QCOMPARE(r.backend.requestSliceSquelch(0, sql), ReceiveDispatch::Dispatched);
        QTRY_COMPARE(lastSql().first, std::optional<bool>(true));
        QCOMPARE(lastSql().second, std::optional<int>(0));
        QTest::qWait(100);
        QCOMPARE(panelCommands(r).size(), sent);
        QVERIFY(!panelCommands(r).contains(QStringLiteral("set sql 1")));
        // On at 0 -> off: nothing to send either, shown at once.
        sql.enabled = false;
        QCOMPARE(r.backend.requestSliceSquelch(0, sql), ReceiveDispatch::Dispatched);
        QTRY_COMPARE(lastSql().first, std::optional<bool>(false));
        QCOMPARE(panelCommands(r).size(), sent);
        // From a level set at the radio (on at 5), on at 0 sends 0 and its echo reads on at 0.
        r.sendState(QByteArray(s).replace("\"sql\":0", "\"sql\":5"));
        QTRY_COMPARE(lastSql().second, std::optional<int>(5));
        QCOMPARE(lastSql().first, std::optional<bool>(true));
        sql.enabled = true;
        QCOMPARE(r.backend.requestSliceSquelch(0, sql), ReceiveDispatch::Dispatched);
        QTRY_COMPARE(panelCommands(r).size(), sent + 1);
        QCOMPARE(panelCommands(r).last(), QStringLiteral("set sql 0"));
        r.sliceSpy.clear();
        r.sendState(s);
        QTRY_COMPARE(lastSql().first, std::optional<bool>(true));
        QCOMPARE(lastSql().second, std::optional<int>(0));
        // A level from the radio ends on-at-0: its later 0 is the radio's off, level kept.
        r.sendState(QByteArray(s).replace("\"sql\":0", "\"sql\":7"));
        QTRY_COMPARE(lastSql().second, std::optional<int>(7));
        r.sliceSpy.clear();
        r.sendState(s);
        QTRY_COMPARE(lastSql().first, std::optional<bool>(false));
        QCOMPARE(lastSql().second, std::optional<int>());

        // A drag: the first value at once, then only the latest per window.
        const qsizetype before = panelCommands(r).size();
        for (int v : {50, 51, 52, 53, 54}) { r.backend.setPanRfGain(QStringLiteral("0"), v); }
        QTRY_VERIFY(panelCommands(r).contains(QStringLiteral("set rfg 54")));
        QTest::qWait(150);
        QCOMPARE(panelCommands(r).mid(before),
                 (QStringList{QStringLiteral("set rfg 50"), QStringLiteral("set rfg 54")}));
        // Not confirmed: back to the radio's 63 after the settle time.
        gain.clear();
        QTRY_COMPARE_WITH_TIMEOUT(gain.count(), 1, 1500);
        QCOMPARE(gain.first().at(1).toInt(), 63);
        // Changed at the radio: published.
        r.sendState(QByteArray(s).replace("\"rfg\":63", "\"rfg\":20"));
        QTRY_COMPARE(gain.count(), 2);
        QCOMPARE(gain.last().at(1).toInt(), 20);

        // What the Panel has no `set` for.
        SliceDspRequest anf = nb;
        anf.feature = SliceDspRequest::Feature::Anf;
        QCOMPARE(r.backend.requestSliceDsp(0, anf), ReceiveDispatch::Unsupported);
        SliceDspRequest level = nb;
        level.field = SliceDspRequest::Field::Level;
        level.level = 5;
        QCOMPARE(r.backend.requestSliceDsp(0, level), ReceiveDispatch::Unsupported);
        SliceSquelchRequest autoSql;
        autoSql.kind = SliceSquelchRequest::Kind::Automatic;
        QCOMPARE(r.backend.requestSliceSquelch(0, autoSql), ReceiveDispatch::Unsupported);
    }

    // LOCK is AetherSDR's VFO lock, both ways (`set lock`, `ulock`); unpaired it stays the
    // radio's; a request not confirmed shows the radio's again; an app's hold (lock without
    // ulock) is not the VFO lock, and the tune or mode change it refuses is said, once per hold.
    void lockIsTheRadiosLock()
    {
        Session r(unlocked(), 400);
        QVERIFY(r.ready());
        QVERIFY(r.backend.capabilities().hasRadioDialLock);
        QSignalSpy lockSpy(&r.backend, &IRadioBackend::radioDialLockChanged);
        const QByteArray userLocked = QByteArray(unlocked()).replace("\"lock\":0", "\"lock\":1")
                                                            .replace("\"ulock\":0", "\"ulock\":1");
        const QByteArray appHold = QByteArray(unlocked()).replace("\"lock\":0", "\"lock\":1");

        // Unpaired: refused, nothing sent, the radio's lock shown again.
        QCOMPARE(r.backend.requestSliceLock(0, true), ReceiveDispatch::Unsupported);
        QCOMPARE(lockSpy.count(), 1);
        QCOMPARE(lockSpy.last().at(0).toBool(), false);
        QVERIFY(!panelCommands(r).contains(QStringLiteral("set lock 1")));
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));

        // Set at the radio: shown.
        lockSpy.clear();
        r.sendState(userLocked);
        QTRY_COMPARE(lockSpy.count(), 1);
        QCOMPARE(lockSpy.last().at(0).toBool(), true);
        // Off from AetherSDR: `set lock 0`, held until the radio shows it.
        lockSpy.clear();
        QCOMPARE(r.backend.requestSliceLock(0, false), ReceiveDispatch::Dispatched);
        QTRY_VERIFY(panelCommands(r).contains(QStringLiteral("set lock 0")));
        QTest::qWait(100);
        QCOMPARE(lockSpy.count(), 0);
        r.sendState(unlocked());
        QTRY_COMPARE(lockSpy.count(), 1);
        QCOMPARE(lockSpy.last().at(0).toBool(), false);
        // On, never confirmed: the radio's (off) again after the settle time.
        lockSpy.clear();
        QCOMPARE(r.backend.requestSliceLock(0, true), ReceiveDispatch::Dispatched);
        QTRY_VERIFY(panelCommands(r).contains(QStringLiteral("set lock 1")));
        QTRY_COMPARE_WITH_TIMEOUT(lockSpy.count(), 1, 1500);
        QCOMPARE(lockSpy.last().at(0).toBool(), false);
        // Already so: shown at once, nothing sent.
        lockSpy.clear();
        const qsizetype sent = panelCommands(r).size();
        QCOMPARE(r.backend.requestSliceLock(0, false), ReceiveDispatch::Dispatched);
        QCOMPARE(lockSpy.count(), 1);
        QCOMPARE(panelCommands(r).size(), sent);

        // An app's hold: the VFO lock stays off; a refused tune or mode change is said once,
        // naming the app; a new hold is said again.
        QSignalSpy warn(&r.backend, &IRadioBackend::configurationWarning);
        lockSpy.clear();
        r.sendState(appHold);
        QTest::qWait(100);
        QCOMPARE(lockSpy.count(), 0);
        r.backend.setSliceFrequency(0, 7.080e6);
        r.backend.setSliceFrequency(0, 7.081e6);
        r.backend.setSliceMode(0, QStringLiteral("LSB"));
        QTRY_COMPARE(warn.count(), 1);
        QVERIFY(warn.first().at(0).toString().contains(QStringLiteral("FT8")));
        QTest::qWait(100);
        QCOMPARE(warn.count(), 1);
        r.sendState(unlocked());
        QTest::qWait(100);
        r.sendState(appHold);
        QTest::qWait(100);
        r.backend.setSliceFrequency(0, 7.082e6);
        QTRY_COMPARE(warn.count(), 2);
        // The operator's own LOCK is shown on the VFO lock, not said.
        r.sendState(userLocked);
        QTRY_VERIFY(!lockSpy.isEmpty() && lockSpy.last().at(0).toBool());
        r.backend.setSliceFrequency(0, 7.083e6);
        QTest::qWait(100);
        QCOMPARE(warn.count(), 2);
    }

    void controlHeldByUsNeedsNoTake()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        r.backend.setPanRfGain(QStringLiteral("0"), 40);
        QTRY_VERIFY(panelCommands(r).contains(QStringLiteral("set rfg 40")));
        QTest::qWait(100);
        QCOMPARE(panelCommands(r), QStringList{QStringLiteral("set rfg 40")});
    }

    // The Panel's refusal gives back what was asked over the Panel, and leaves a TCI
    // setting on its way alone.
    void panelRefusalSnapsBackAtOnce()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl local 0")));
        QSignalSpy gain(&r.backend, &IRadioBackend::panRfGainChanged);
        r.backend.setSliceFrequency(0, 7.080e6);
        r.backend.setPanRfGain(QStringLiteral("0"), 40);
        QTRY_VERIFY(panelCommands(r).contains(QStringLiteral("set rfg 40")));
        QCOMPARE(panelCommands(r).first(), QStringLiteral("control take"));
        QCOMPARE(gain.count(), 0);
        r.panel.socket->sendTextMessage(QStringLiteral("err controlled by the radio's operator: take control first"));
        QTRY_COMPARE_WITH_TIMEOUT(gain.count(), 1, 500);
        QCOMPARE(gain.first().at(1).toInt(), 63);
        QCOMPARE(r.sliceSpy.count(), 0);                       // the frequency is still settling
    }

    void nothingIsSentWhileTheRadioTransmits()
    {
        Session r(unlocked(), 5000);
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl tci 0")));
        txSpy.clear();                                         // the connect delta says mox false
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QTRY_VERIFY(lastMox(txSpy));
        r.backend.setSliceFrequency(0, 7.080e6);
        QCOMPARE(r.sliceSpy.count(), 1);                       // snapped back at once
        const auto d = r.sliceSpy.first().at(1).value<SliceDelta>();
        QVERIFY(d.frequency && std::abs(*d.frequency - 7.074) < 1e-9);
        QTest::qWait(150);
        QVERIFY(panelCommands(r).isEmpty());                   // no control take, no set
        QVERIFY(r.tciRequests().isEmpty());
    }

    void controlMovedIsToldOnce()
    {
        Session r(unlocked(), 5000);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        QSignalSpy warnSpy(&r.backend, &IRadioBackend::configurationWarning);
        QVERIFY(sendInfoLine(r, QStringLiteral("ctl local 0")));
        QCOMPARE(warnSpy.count(), 1);
        QVERIFY(sendInfoLine(r, QStringLiteral("ctl none 0")));   // already not ours: nothing more
        QCOMPARE(warnSpy.count(), 1);
    }

    void controlBorrowedByOurOwnKeyingIsNotAWarning()
    {
        Session r(unlocked(), 5000);
        QSignalSpy txSpy(&r.backend, &IRadioBackend::transmitChanged);
        QVERIFY(r.ready());
        QVERIFY(becomePaired(r, QStringLiteral("ctl browser AetherSDR test 1")));
        TxTestAuthority auth;
        r.backend.setKeying(true, auth.operation);
        txSpy.clear();
        r.panel.socket->sendTextMessage(QStringLiteral("tx 1"));
        QTRY_VERIFY(lastMox(txSpy));
        QSignalSpy warnSpy(&r.backend, &IRadioBackend::configurationWarning);
        QVERIFY(sendInfoLine(r, QStringLiteral("ctl tci 0")));
        QTest::qWait(100);
        QCOMPARE(warnSpy.count(), 0);
    }
};

QTEST_GUILESS_MAIN(X6200BackendTest)
#include "x6200_backend_test.moc"
