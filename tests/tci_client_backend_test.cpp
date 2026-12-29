// TciClientBackend (family "tci") with an injected transport: no socket and no peer. The
// greeting is input data, as tcid (2026-12-27) sends it. Pins:
//  - it connects, also when the values come after `ready`, and plays the receive audio;
//  - tuning reaches the radio, and never while the radio is on the air;
//  - a lost server ends the session;
//  - nothing that could key the radio is ever sent.
#include "TxTestAuthority.h"
#include "core/backends/tci/TciClientBackend.h"
#include "core/backends/tci/TciClientProtocol.h"
#include "core/backends/tci/TciTransport.h"

#include <QElapsedTimer>
#include <QHostAddress>
#include <QSignalSpy>
#include <QTimer>
#include <QtTest>

#include <cmath>

using namespace AetherSDR;
using namespace AetherSDR::tci;

namespace {

const QString kAudioLines = QStringLiteral(
    "audio_samplerate:48000;audio_stream_sample_type:float32;audio_stream_channels:2;audio_stream_samples:2048;"
    "tx_stream_audio_buffering:50;");
// tcid, all in one text frame.
const QString kTcid = QStringLiteral(
    "vfo_limits:150000,1500000000;if_limits:0,0;trx_count:1;channels_count:2;device:Dummy;receive_only:false;"
    "modulations_list:usb,lsb,cw,cwr,am,fm,rtty,wfm,rttyr;protocol:ExpertSDR3,2.1;rx_enable:0,true;"
    "vfo:0,0,14074000;dds:0,14074000;vfo:0,1,146000000;modulation:0,usb;rx_filter_band:0,300,2700;"
    "rit_enable:0,false;rit_offset:0,0;xit_enable:0,false;xit_offset:0,0;drive:0,30;agc_mode:0,normal;"
    "tx_enable:0,true;trx:0,false;tune:0,false;") + kAudioLines + QStringLiteral("start;ready;");

QByteArray header(quint32 type, quint32 length, quint32 receiver = 0)
{
    TciAudioHeader h{};
    h.receiver = receiver;
    h.sampleRate = 24000;
    h.format = 3;
    h.length = length;
    h.type = type;
    h.channels = 1;
    return QByteArray(reinterpret_cast<const char*>(&h), sizeof(h));
}
QByteArray rxFrame(int samples, float value = 0.5f)
{
    QByteArray b = header(kTypeRxAudio, static_cast<quint32>(samples));
    for (int i = 0; i < samples; ++i) { b.append(reinterpret_cast<const char*>(&value), 4); }
    return b;
}
// Below the link: what it sends is written down, what a server would send is fed in.
class InjectedTransport : public TciTransport {
public:
    InjectedTransport(QString greeting, QStringList* texts)
        : m_greeting(std::move(greeting)), m_texts(texts) {}

    void open(const QUrl&) override
    {
        QTimer::singleShot(0, this, [this] {
            m_open = true;
            emit opened();
            if (m_open && !m_greeting.isEmpty()) { emit textReceived(m_greeting); }
        });
    }
    bool isOpen() const override { return m_open; }
    QHostAddress peerAddress() const override { return QHostAddress(QHostAddress::LocalHost); }
    void sendText(const QString& text) override { m_texts->append(text); }
    void ping() override
    {
        QTimer::singleShot(0, this, [this] { if (m_open) { emit pong(1); } });
    }
    void close() override { m_open = false; }
    void abort() override { m_open = false; }

    // The server's side. Queued, as a socket's messages are.
    void sendTextMessage(const QString& text)
    {
        QTimer::singleShot(0, this, [this, text] { if (m_open) { emit textReceived(text); } });
    }
    void sendBinaryMessage(const QByteArray& frame)
    {
        QTimer::singleShot(0, this, [this, frame] { if (m_open) { emit binaryReceived(frame); } });
    }
    void dropLink()
    {
        QTimer::singleShot(0, this, [this] {
            m_open = false;
            emit lost(QString());
        });
    }

private:
    QString m_greeting;
    QStringList* m_texts;
    bool m_open = false;
};

struct Session {
    explicit Session(const QString& greeting, int settleMs = 1500)
        : backend(nullptr, [this, greeting] {
              auto transport = std::make_unique<InjectedTransport>(greeting, &received);
              socket = transport.get();
              return transport;
          }),
          connectedSpy(&backend, &IRadioBackend::connected), disconnectedSpy(&backend, &IRadioBackend::disconnected),
          errorSpy(&backend, &IRadioBackend::connectionError), slices(&backend, &IRadioBackend::sliceChanged),
          warnings(&backend, &IRadioBackend::configurationWarning), meters(&backend, &IRadioBackend::meterUpdate)
    {
        request.host = QStringLiteral("127.0.0.1");
        request.port = 50002;
        request.params.insert(QStringLiteral("tci.settleMs"), settleMs);
    }
    bool connectNow()
    {
        backend.connectRadio(request);
        const bool ok = QTest::qWaitFor([&] { return connectedSpy.count() == 1 && received.size() >= 5; });
        if (ok) { settled = received.size(); }
        return ok;
    }
    void say(const char* text) { socket->sendTextMessage(QString::fromLatin1(text)); }
    // Commands since the connect.
    QStringList sent() const { return received.mid(settled); }
    template <typename Delta, typename Field>
    static auto last(const QSignalSpy& spy, int arg, Field field)
    {
        using Value = std::decay_t<decltype(std::declval<Delta>().*field)>;
        for (auto it = spy.crbegin(); it != spy.crend(); ++it) {
            const auto d = it->at(arg).template value<Delta>();
            if (d.*field) { return d.*field; }
        }
        return Value{};
    }
    template <typename Field> auto slice(Field f) const { return last<SliceDelta>(slices, 1, f); }
    std::optional<double> meter(const char* id) const
    {
        for (auto it = meters.crbegin(); it != meters.crend(); ++it) {
            if (it->at(0).toString() == QLatin1String(id)) { return it->at(1).toDouble(); }
        }
        return std::nullopt;
    }

    QPointer<InjectedTransport> socket;
    QStringList received;
    qsizetype settled = 0;
    RadioConnectRequest request;
    TciClientBackend backend;
    QSignalSpy connectedSpy, disconnectedSpy, errorSpy, slices, warnings, meters;
};

}  // namespace

class TciClientBackendTest : public QObject {
    Q_OBJECT

private slots:
    void connectsAndPublishesInOrder()
    {
        Session r(kTcid);
        QStringList order;
        connect(&r.backend, &IRadioBackend::connected, this, [&] { order << "connected"; });
        connect(&r.backend, &IRadioBackend::capabilitiesChanged, this, [&] { order << "caps"; });
        connect(&r.backend, &IRadioBackend::panCenterBandwidthChanged, this, [&] { order << "pan"; });
        connect(&r.backend, &IRadioBackend::sliceChanged, this, [&] { order << "slice"; });
        QVERIFY(r.connectNow());
        QCOMPARE(order, (QStringList{"connected", "caps", "pan", "slice"}));
        QCOMPARE(r.received, (QStringList{"rx_sensors_enable:true,100;", "audio_samplerate:24000;",
                                          "audio_stream_sample_type:float32;", "audio_stream_channels:1;",
                                          "audio_start:0;"}));
        const auto first = r.slices.first().at(1).value<SliceDelta>();
        QVERIFY(std::abs(first.frequency.value() - 14.074) < 1e-9);      // channel B did not win
        QCOMPARE(first.mode.value(), QStringLiteral("USB"));
        QCOMPARE(first.filterLow.value(), 300);
        QCOMPARE(first.filterHigh.value(), 2700);
        QCOMPARE(first.agcMode.value(), QStringLiteral("med"));
        QCOMPARE(first.modeList.value(), (QStringList{"USB", "LSB", "CW", "CWL", "AM", "FM", "RTTY", "WFM"}));

        const RadioCapabilities c = r.backend.capabilities();
        QCOMPARE(c.family, QStringLiteral("tci"));
        QCOMPARE(c.model, QStringLiteral("Dummy"));
        QVERIFY(c.panWithoutSpectrum);                                   // or the connecting overlay never ends
        QCOMPARE(c.sliceFrequencyControl.maximumHz, qint64{1500000000});

        r.say("rx_channel_sensors:0,0,-73.0;");
        QTRY_COMPARE(r.meter("SLC:LEVEL").value_or(0.0), -73.0);
        QSignalSpy audio(&r.backend, &IRadioBackend::audioFrameReady);
        QSignalSpy sliceAudio(&r.backend, &IRadioBackend::sliceAudioFrameReady);
        r.socket->sendBinaryMessage(rxFrame(1024));
        QTRY_COMPARE(audio.count(), 1);
        QCOMPARE(sliceAudio.count(), 1);
        const auto pcm = audio.first().at(0).value<PcmFrame>();
        QCOMPARE(pcm.stream().format.sampleRateHz, 24000);
        QCOMPARE(pcm.frameCount(), qsizetype(1024));
        QCOMPARE(pcm.samples().at(1), 0.5f);
    }

    // Whatever the server says of its transmitter, this client declares none and asks for none.
    void nothingHereCanTransmit()
    {
        QString greeting = kTcid;
        greeting.replace(QStringLiteral("start;ready;"), QStringLiteral("tune_drive:0,10;cw_macros_speed:20;start;ready;"));
        greeting.replace(QStringLiteral("modulation:0,usb;"), QStringLiteral("modulation:0,cw;"));
        Session r(greeting);
        QSignalSpy keyed(&r.backend, &IRadioBackend::keyingStateConfirmed);
        QVERIFY(r.connectNow());
        const RadioCapabilities c = r.backend.capabilities();
        QVERIFY(!c.canTransmit && !c.takesTxAudioOverSeam && !c.transmitDriveControl && !c.hasRadioSideCwKeyer);
        QCOMPARE(r.slice(&SliceDelta::txSlice).value(), false);
        TxTestAuthority auth;
        r.backend.setKeying(true, auth.operation);
        r.backend.setTune(true, 10, auth.operation);
        r.backend.setTxPower(50);
        QVERIFY(!r.backend.sendCwText(QStringLiteral("CQ"), auth.operation).isEmpty());
        QCOMPARE(r.backend.requestTransmitControl({TransmitControlRequest::Field::RfPower, 45}), ReceiveDispatch::Unsupported);
        QCOMPARE(r.backend.requestSliceControl(0, {SliceControlRequest::Field::TxSlice, true}), ReceiveDispatch::Unsupported);
        r.say("trx:0,true;");
        QTest::qWait(150);
        QVERIFY(r.sent().isEmpty());
        QCOMPARE(keyed.count(), 0);
    }

    // The operator transmits at the radio: a new frequency would move the transmitter, and
    // some servers go on sending receive audio.
    void nothingIsSetWhileTheRadioTransmits()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        QSignalSpy audio(&r.backend, &IRadioBackend::audioFrameReady);
        r.say("trx:0,true;");
        r.socket->sendBinaryMessage(rxFrame(1024));
        QTest::qWait(50);
        r.slices.clear();
        r.backend.setSliceFrequency(0, 14080000.0);
        QTRY_COMPARE(r.slices.count(), 1);                               // undone at once
        QVERIFY(std::abs(*r.slice(&SliceDelta::frequency) - 14.074) < 1e-9);
        QVERIFY(r.sent().isEmpty());
        QCOMPARE(audio.count(), 0);
        r.say("trx:0,false;");
        r.socket->sendBinaryMessage(rxFrame(1024));
        QTRY_COMPARE(audio.count(), 1);
        r.backend.setSliceFrequency(0, 14080000.0);
        QTRY_COMPARE(r.sent(), QStringList{"vfo:0,0,14080000;"});
    }

    // tcid sends values when its radio first answers, which can be after `ready`.
    void valuesAfterReadyConnectAndEnableControls()
    {
        Session r(QStringLiteral("device:Late;modulations_list:usb,cw;start;ready;"));
        r.backend.connectRadio(r.request);
        QTRY_VERIFY(!r.received.isEmpty());
        QCOMPARE(r.connectedSpy.count(), 0);
        r.say("vfo:0,0,7000000;modulation:0,usb;");
        QTRY_COMPARE(r.connectedSpy.count(), 1);
        QVERIFY(!r.backend.capabilities().receiveDspControl->features.contains(ReceiveDspControl::Feature::Agc));
        QSignalSpy caps(&r.backend, &IRadioBackend::capabilitiesChanged);
        r.say("agc_mode:0,fast;");
        QTRY_COMPARE(caps.count(), 1);
        QVERIFY(r.backend.capabilities().receiveDspControl->features.contains(ReceiveDspControl::Feature::Agc));
        QCOMPARE(r.slice(&SliceDelta::agcMode).value(), QStringLiteral("fast"));
        r.say("agc_mode:0,off;");
        QTRY_COMPARE(r.slice(&SliceDelta::agcMode).value(), QStringLiteral("off"));
        QCOMPARE(caps.count(), 1);                                       // once, not on every value
    }

    void frequencyMovesOnlyOnTheServersReport()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        r.slices.clear();
        r.backend.setSliceFrequency(0, 14080000.0);
        QTRY_COMPARE(r.sent(), QStringList{"vfo:0,0,14080000;"});
        QTest::qWait(100);
        QCOMPARE(r.slices.count(), 0);
        r.say("vfo:0,0,14080000;");
        QTRY_VERIFY(r.slice(&SliceDelta::frequency) && std::abs(*r.slice(&SliceDelta::frequency) - 14.08) < 1e-9);
        // A change at the radio is shown as it comes; channel B and other receivers are not ours.
        r.say("vfo:0,1,1000000;vfo:1,0,2000000;vfo:0,0,14090000;");
        QTRY_VERIFY(std::abs(*r.slice(&SliceDelta::frequency) - 14.09) < 1e-9);
        QCOMPARE(r.slices.count(), 2);
        QCOMPARE(r.warnings.count(), 0);
        // Already there: a server need not answer, so nothing is asked.
        r.backend.setSliceFrequency(0, 14090000.0);
        QTest::qWait(100);
        QCOMPARE(r.sent().size(), 1);
    }

    void lostServerIsAnErrorThenSilence()
    {
        Session r(kTcid, 300);
        QVERIFY(r.connectNow());
        r.backend.setSliceFrequency(0, 14080000.0);
        QTRY_COMPARE(r.sent().size(), 1);
        r.socket->dropLink();
        QTRY_COMPARE(r.disconnectedSpy.count(), 1);
        QCOMPARE(r.errorSpy.count(), 1);
        r.slices.clear();
        QTest::qWait(500);                                               // past the settle time
        QCOMPARE(r.slices.count(), 0);
        QCOMPARE(r.disconnectedSpy.count(), 1);
        QCOMPARE(r.errorSpy.count(), 1);
    }
};

QTEST_GUILESS_MAIN(TciClientBackendTest)
#include "tci_client_backend_test.moc"
