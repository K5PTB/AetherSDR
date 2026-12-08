// X6200Backend (family "x6200", M1 view-only) against two in-process fake radios:
// a Panel and a TCI QWebSocketServer on 127.0.0.1 and ephemeral ports. Nothing
// leaves the machine. Pins:
//  - connected() once, after the Panel's hello AND first state, then the Icom order
//    (capabilities, pan, slice);
//  - state -> slice frequency/mode/filter, pan centre/width, deltas only, a new
//    boot as a full refresh;
//  - spectrum -> 1024 dBm floats (skipped while the radio transmits), S-meter,
//    RX audio as 24 kHz stereo on both publish paths;
//  - view-only: setters and setKeying send the radio NOTHING beyond the allowed
//    handshake texts;
//  - disconnectRadio(): disconnected() exactly once, nothing after it.
#include "TxTestAuthority.h"
#include "core/backends/xiegu/OpenX6Protocol.h"
#include "core/backends/xiegu/X6200Backend.h"

#include <QHostAddress>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QWebSocket>
#include <QWebSocketServer>
#include <QtEndian>
#include <QtTest>

#include <cmath>
#include <cstring>

using namespace AetherSDR;
using namespace AetherSDR::xiegu;

namespace {

const QByteArray kState =
    "{\"freq\":7074000,\"mode\":3,\"flo\":100,\"fhi\":2900,\"kt\":700,\"agc\":3,\"pre\":0,\"att\":0,\"nb\":0,\"nr\":0,"
    "\"sql\":0,\"rfg\":63,\"vol\":0,\"pwr\":5.0,\"step\":500,\"zoom\":4,\"vfo\":0,\"atu\":1,\"bat\":-1,\"tx\":0,"
    "\"lock\":1,\"tune\":0,\"tune_s\":15,\"ulock\":0,\"cwrise\":1,\"app\":\"FT8\"}";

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
            if (onConnect) { onConnect(socket); }
        });
    }
    quint16 port() const { return server.serverPort(); }
    QWebSocketServer server;
    QWebSocket* socket = nullptr;
    QStringList received;
    int connections = 0;
    bool listening = false;
    std::function<void(QWebSocket*)> onConnect;
};

}  // namespace

class X6200BackendTest : public QObject {
    Q_OBJECT

    static bool allowedPanelText(const QString& t)
    {
        static const QRegularExpression re(QStringLiteral("^(screen 0|panel 1|ping [0-9]+)$"));
        return re.match(t).hasMatch();
    }
    static bool allowedTciText(const QString& t)
    {
        return QStringList{"audio_samplerate:24000;", "audio_stream_sample_type:float32;",
                           "audio_stream_channels:1;", "audio_start:0;", "audio_stop:0;"}.contains(t);
    }

private slots:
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
        QSignalSpy audioSpy(&backend, &IRadioBackend::audioFrameReady);
        QSignalSpy sliceAudioSpy(&backend, &IRadioBackend::sliceAudioFrameReady);
        connect(&backend, &IRadioBackend::connected, this, [&] { order << "connected"; });
        connect(&backend, &IRadioBackend::capabilitiesChanged, this, [&] { order << "caps"; });
        connect(&backend, &IRadioBackend::panCenterBandwidthChanged, this, [&] { order << "pan"; });
        connect(&backend, &IRadioBackend::sliceChanged, this, [&] { order << "slice"; });

        QVERIFY(!backend.capabilities().canTransmit);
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
        QVERIFY(!first.txSlice.value_or(true));

        QCOMPARE(meterDefSpy.count(), 1);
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

        // VIEW-ONLY: setters answer with the radio's own value and send nothing.
        sliceSpy.clear();
        const QStringList panelSeen = panel.received;
        const QStringList tciSeen = tci.received;
        backend.setSliceFrequency(0, 14.074e6);
        backend.setSliceMode(0, QStringLiteral("USB"));
        backend.setSliceFilter(0, 300, 2700);
        backend.setSliceAgc(0, QStringLiteral("fast"), 50);
        backend.setPanCenter(QStringLiteral("0"), 14.074e6, IRadioBackend::PanCenterIntent::Drag);
        TxTestAuthority authority;
        backend.setKeying(true, authority.operation);
        backend.setKeying(false, authority.operation);
        backend.invokeExtension(QStringLiteral("x6200"), QStringLiteral("anything"), 0);
        QVERIFY(sliceSpy.count() >= 1);
        const auto snap = sliceSpy.first().at(1).value<SliceDelta>();
        QVERIFY(snap.frequency && std::abs(*snap.frequency - 7.075) < 1e-9);   // the radio's, not 14.074
        QCOMPARE(snap.mode.value_or(QString()), QStringLiteral("DIGU"));
        QTest::qWait(250);
        QCOMPARE(panel.received, panelSeen);
        QCOMPARE(tci.received, tciSeen);
        for (const QString& t : panel.received) { QVERIFY2(allowedPanelText(t), qPrintable(t)); }
        for (const QString& t : tci.received) { QVERIFY2(allowedTciText(t), qPrintable(t)); }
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
        for (const QString& t : tci.received) { QVERIFY2(allowedTciText(t), qPrintable(t)); }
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
};

QTEST_GUILESS_MAIN(X6200BackendTest)
#include "x6200_backend_test.moc"
