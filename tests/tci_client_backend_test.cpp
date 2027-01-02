// TciClientBackend (family "tci") with an injected transport: no socket and no peer. The
// greetings are input data, as tcid (2026-12-27) and the Xiegu X6200's OpenX6X00 firmware
// send them. Pins:
//  - it connects, also when the values come after `ready`, and plays the receive audio;
//  - tuning reaches the radio, and never while the radio is on the air;
//  - a lost server ends the session, and is told as a danger when the radio was on the air;
//  - transmit: one start per key, never retried; an unkey is never gated; every way a
//    transmission has to end, and every state in which none may start;
//  - a KiwiSDR on the pan gives it a spectrum and nothing else: the slice, the meters and
//    the server hear nothing of it, transmit works as ever, and it ends with the session.
#include "TestSettingsProfile.h"
#include "TxTestAuthority.h"
#include "core/AppSettings.h"
#include "core/backends/tci/TciClientBackend.h"
#include "core/backends/tci/TciClientProtocol.h"
#include "core/backends/tci/TciTransport.h"

#include <QElapsedTimer>
#include <QHostAddress>
#include <QSignalSpy>
#include <QTimer>
#include <QtTest>

#include <algorithm>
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
// OpenX6X00: TCI 1.9, no `normal` AGC, edges in its own form.
const QString kOpenX = QStringLiteral(
    "protocol:ExpertSDR3,1.9;device:OpenX6X00;receive_only:false;trx_count:1;channels_count:1;"
    "vfo_limits:100000,55000000;if_limits:-48000,48000;modulations_list:lsb,usb,digl,digu,cw,cwr,am,nfm,sam,wfm;")
    + kAudioLines + QStringLiteral(
    "vfo:0,0,7030000;modulation:0,cw;rx_filter_band:0,300,1100;agc_mode:0,auto;rit_enable:0,false;rit_offset:0,0;"
    "drive:0,62;trx:0,false;cw_macros_speed:20;cw_keyer_speed:20;start;ready;");

QByteArray header(quint32 type, quint32 length, quint32 receiver = 0)
{
    TciAudioHeader h{};
    h.receiver = receiver;
    h.sampleRate = 24000;
    h.format = 3;
    h.length = length;
    h.type = type;
    h.channels = 1;
    return encodeHeader(h);
}
QByteArray rxFrame(int samples, float value = 0.5f)
{
    QByteArray b = header(kTypeRxAudio, static_cast<quint32>(samples));
    for (int i = 0; i < samples; ++i) { b.append(reinterpret_cast<const char*>(&value), 4); }
    return b;
}
QByteArray askFrame(int samples) { return header(kTypeTxChrono, static_cast<quint32>(samples)); }
QByteArray int16Stereo(int frames, qint16 value)
{
    QByteArray b;
    for (int i = 0; i < frames * 2; ++i) { b.append(reinterpret_cast<const char*>(&value), 2); }
    return b;
}

// Below the link: what it sends is written down, what a server would send is fed in.
class InjectedTransport : public TciTransport {
public:
    InjectedTransport(QString greeting, QStringList* texts, QList<QByteArray>* frames)
        : m_greeting(std::move(greeting)), m_texts(texts), m_frames(frames) {}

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
    void sendBinary(const QByteArray& frame) override { m_frames->append(frame); }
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
    QList<QByteArray>* m_frames;
    bool m_open = false;
};

struct Session {
    explicit Session(const QString& greeting, int settleMs = 1500, int txLagLimitMs = 60000)
        : backend(nullptr, [this, greeting] {
              auto transport = std::make_unique<InjectedTransport>(greeting, &received, &binary);
              socket = transport.get();
              return transport;
          }),
          connectedSpy(&backend, &IRadioBackend::connected), disconnectedSpy(&backend, &IRadioBackend::disconnected),
          errorSpy(&backend, &IRadioBackend::connectionError), slices(&backend, &IRadioBackend::sliceChanged),
          transmits(&backend, &IRadioBackend::transmitChanged), failures(&backend, &IRadioBackend::transmitFailed),
          warnings(&backend, &IRadioBackend::configurationWarning), meters(&backend, &IRadioBackend::meterUpdate)
    {
        request.host = QStringLiteral("127.0.0.1");
        request.port = 50002;
        request.params.insert(QStringLiteral("tci.settleMs"), settleMs);
        request.params.insert(QStringLiteral("tci.txLagLimitMs"), txLagLimitMs);
    }
    bool connectNow()
    {
        backend.connectRadio(request);
        const bool ok = QTest::qWaitFor([&] { return connectedSpy.count() == 1 && received.size() >= 6; });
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
    template <typename Field> auto transmit(Field f) const { return last<TransmitDelta>(transmits, 0, f); }
    std::optional<double> meter(const char* id) const
    {
        for (auto it = meters.crbegin(); it != meters.crend(); ++it) {
            if (it->at(0).toString() == QLatin1String(id)) { return it->at(1).toDouble(); }
        }
        return std::nullopt;
    }

    QPointer<InjectedTransport> socket;
    QStringList received;
    QList<QByteArray> binary;
    qsizetype settled = 0;
    RadioConnectRequest request;
    TciClientBackend backend;
    QSignalSpy connectedSpy, disconnectedSpy, errorSpy, slices, transmits, failures, warnings, meters;
};

const QString kKey = QStringLiteral("trx:0,true,tci;");
const QString kUnkey = QStringLiteral("trx:0,false;");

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
        QCOMPARE(r.received, (QStringList{"rx_sensors_enable:true,100;", "tx_sensors_enable:true,100;",
                                          "audio_samplerate:24000;", "audio_stream_sample_type:float32;",
                                          "audio_stream_channels:1;", "audio_start:0;"}));
        const auto first = r.slices.first().at(1).value<SliceDelta>();
        QVERIFY(std::abs(first.frequency.value() - 14.074) < 1e-9);      // channel B did not win
        QCOMPARE(first.mode.value(), QStringLiteral("USB"));
        QCOMPARE(first.filterLow.value(), 300);
        QCOMPARE(first.filterHigh.value(), 2700);
        QCOMPARE(first.agcMode.value(), QStringLiteral("med"));
        QCOMPARE(first.modeList.value(), (QStringList{"USB", "LSB", "CW", "CWL", "AM", "FM", "RTTY", "WFM"}));
        QCOMPARE(r.transmit(&TransmitDelta::rfPower).value(), 30);

        const RadioCapabilities c = r.backend.capabilities();
        QCOMPARE(c.family, QStringLiteral("tci"));
        QCOMPARE(c.model, QStringLiteral("Dummy"));
        QVERIFY(c.canTransmit && c.takesTxAudioOverSeam && c.transmitDriveControl);
        QVERIFY(!c.hasRadioSideCwKeyer);                                 // no keyer speed was reported
        QCOMPARE(c.sliceFrequencyControl.maximumHz, qint64{1500000000});
        QCOMPARE(c.txPowerMaxWatts, 0.0);                                // TCI does not say: not known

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
        QTRY_VERIFY(r.received.size() >= 2);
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

    void keyIsTakenWhenTheServerAsksForAudio()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        TxTestAuthority auth;
        QSignalSpy confirmed(&r.backend, &IRadioBackend::keyingStateConfirmed);
        QSignalSpy speaker(&r.backend, &IRadioBackend::audioFrameReady);
        r.backend.setKeying(true, auth.operation);
        r.backend.setKeying(true, auth.operation);                       // held: no second start
        QTRY_COMPARE(r.sent(), QStringList{kKey});
        QTest::qWait(100);
        QCOMPARE(confirmed.count(), 0);                                  // asked is not keyed
        r.say("trx:0,true;");
        QTRY_COMPARE(confirmed.count(), 1);
        QCOMPARE(r.transmit(&TransmitDelta::mox).value(), true);

        r.backend.submitTxAudio(int16Stereo(300, 16384), 24000, TxAudioSource::Microphone, auth.context);
        QCOMPARE(r.backend.finishTxAudio(auth.context), 13 + TciClientBackend::kTxServerTailMs);
        r.socket->sendBinaryMessage(askFrame(512));
        QTRY_COMPARE(r.binary.size(), 1);
        const auto f = parseAudio(r.binary.first());
        QVERIFY(f && f->type == kTypeTxAudio && f->mono.size() == 512);
        QVERIFY(std::abs(f->mono[299] - 0.5f) < 1e-6);
        QCOMPARE(f->mono[300], 0.0f);                                    // silence, never a repeat
        r.say("tx_sensors:0,-20.0,3.0,4.5,1.30;");
        QTRY_COMPARE(r.meter("TX:FWDPWR").value_or(0.0), 4.5);
        QCOMPARE(r.meter("TX:SWR").value_or(0.0), 1.3);
        r.say("tx_sensors:0,-100.0,3.0,4.5,0.0;");                       // no SWR known
        QTest::qWait(100);
        QCOMPARE(r.meter("TX:SWR").value(), 1.3);
        r.socket->sendBinaryMessage(rxFrame(1024));
        // Nothing else is set while on the air.
        r.backend.setSliceFrequency(0, 14080000.0);
        QTest::qWait(100);
        QCOMPARE(speaker.count(), 0);
        QCOMPARE(r.sent(), QStringList{kKey});

        r.backend.setKeying(false, auth.operation);
        QTRY_COMPARE(r.sent(), (QStringList{kKey, kUnkey}));
        r.socket->sendBinaryMessage(askFrame(512));
        QTest::qWait(100);
        QCOMPARE(r.binary.size(), 1);                                    // our over is done: no more audio
        r.say("trx:0,false;");
        QTRY_COMPARE(r.transmit(&TransmitDelta::mox).value(), false);
        QCOMPARE(r.meter("TX:FWDPWR").value(), 0.0);
        QCOMPARE(r.failures.count(), 0);
        r.socket->sendBinaryMessage(rxFrame(1024));
        QTRY_COMPARE(speaker.count(), 1);
    }

    void refusedKeyIsReportedNotRetried()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        TxTestAuthority auth;
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(r.sent(), QStringList{kKey});
        r.say("trx:0,false;");
        QTRY_COMPARE(r.failures.count(), 1);
        QVERIFY(r.failures.first().at(0).toString().contains(QLatin1String("refused")));
        QVERIFY(r.failures.first().at(0).toString().contains(QLatin1String("no working transmit audio")));
        QTest::qWait(TciClientBackend::kKeyConfirmMs + 300);
        QCOMPARE(r.sent().count(kKey), 1);
        QCOMPARE(r.failures.count(), 1);
        r.backend.setKeying(true, auth.operation);                       // the operator keys again
        QTRY_COMPARE(r.sent().count(kKey), 2);
    }

    void unkeyIsNeverGated()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        TxTestAuthority auth;
        r.say("tx_enable:0,false;");                                     // tcid lost its radio
        QTest::qWait(100);
        r.backend.setKeying(true, auth.operation);
        QCOMPARE(r.failures.count(), 1);
        r.backend.setKeying(false, auth.operation);
        QTRY_COMPARE(r.sent(), QStringList{kUnkey});
    }

    void disconnectWhileKeyedUnkeysFirst()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        TxTestAuthority auth;
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(r.sent(), QStringList{kKey});
        r.backend.disconnectRadio();
        QTRY_COMPARE(r.sent(), (QStringList{kKey, kUnkey, "audio_stop:0;"}));
        QCOMPARE(r.disconnectedSpy.count(), 1);
        QCOMPARE(r.errorSpy.count(), 0);
        QVERIFY(!r.backend.isConnected());
    }

    void slowLinkStopsTheTransmissionAndKeyingWaits()
    {
        Session r(kTcid, 1500, 300);
        QVERIFY(r.connectNow());
        TxTestAuthority auth;
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(r.sent().size(), 1);
        r.say("trx:0,true;");
        QElapsedTimer clock;
        clock.start();
        for (int sent = 0; clock.elapsed() < 600; QTest::qWait(10)) {
            while (sent * 512 * 1000 / 24000 <= clock.elapsed()) {
                r.socket->sendBinaryMessage(askFrame(512));
                ++sent;
            }
        }
        QCOMPARE(r.failures.count(), 0);                                 // asks on time
        QTRY_COMPARE_WITH_TIMEOUT(r.failures.count(), 1, 1500);          // asks stopped
        QVERIFY(r.failures.first().at(0).toString().contains(QLatin1String("behind")));
        QTRY_COMPARE(r.sent(), (QStringList{kKey, kUnkey}));
        QTest::qWait(TciClientBackend::kTxTailWarnMs + 200);
        r.backend.setKeying(true, auth.operation);                       // the radio is still on the air
        QCOMPARE(r.failures.count(), 2);
        QCOMPARE(r.sent().count(kKey), 1);
        r.say("trx:0,false;");
        QTRY_COMPARE(r.warnings.count(), 1);
        QVERIFY(r.warnings.first().at(0).toString().contains(QLatin1String("stayed on the air")));
        // On receive, and a ping comes back at once: keying again.
        QTest::qWait(TciClientBackend::kLinkProbeMs + 300);
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(r.sent().count(kKey), 2);
    }

    void transmitSwitchBlocksEveryKeyUntilTheButtonTurnsItOn()
    {
        Session r(kOpenX, 400);
        QVERIFY(r.connectNow());
        TxTestAuthority auth;
        QVERIFY(r.backend.capabilities().operatorTxSwitch);
        QCOMPARE(r.slice(&SliceDelta::txSlice).value(), true);
        QVERIFY(r.backend.requestOperatorTxSwitch(false) != ReceiveDispatch::Unsupported);
        QCOMPARE(r.slice(&SliceDelta::txSlice).value(), false);
        r.backend.setKeying(true, auth.operation);
        QCOMPARE(r.failures.count(), 1);
        QVERIFY(!r.backend.sendCwText(QStringLiteral("CQ"), auth.operation).isEmpty());
        // A program asking for the TX slice does not turn it on.
        const SliceControlRequest claim{SliceControlRequest::Field::TxSlice, true};
        QCOMPARE(r.backend.requestSliceControl(0, claim), ReceiveDispatch::Unsupported);
        r.backend.setKeying(true, auth.operation);
        QCOMPARE(r.failures.count(), 2);
        QTest::qWait(100);
        QVERIFY(r.sent().isEmpty());                                     // the radio heard none of it

        // It stays off over a lost link.
        r.socket->dropLink();
        QTRY_COMPARE(r.disconnectedSpy.count(), 1);
        r.slices.clear();
        r.backend.connectRadio(r.request);
        QTRY_COMPARE(r.connectedSpy.count(), 2);
        QCOMPARE(r.slice(&SliceDelta::txSlice).value(), false);
        r.backend.setKeying(true, auth.operation);
        QCOMPARE(r.failures.count(), 3);

        QVERIFY(r.backend.requestOperatorTxSwitch(true) != ReceiveDispatch::Unsupported);
        QCOMPARE(r.slice(&SliceDelta::txSlice).value(), true);
        r.received.clear();
        r.backend.setKeying(true, auth.operation);
        QTRY_VERIFY(r.received.contains(kKey));
        r.backend.setKeying(false, auth.operation);
        QTRY_VERIFY(r.received.contains(kUnkey));
    }

    void transmitSwitchIsRememberedForEachRadio()
    {
        const RadioSettingsScope here(QStringLiteral("tci"), QStringLiteral("tci:127.0.0.1:50002"));
        const RadioSettingsScope there(QStringLiteral("tci"), QStringLiteral("tci:192.0.2.7:50002"));
        TxTestAuthority auth;
        {
            Session r(kTcid);
            r.backend.configureSettingsScope(here, {});
            QVERIFY(r.connectNow());
            QCOMPARE(r.slice(&SliceDelta::txSlice).value(), true);       // never used: on
            (void)r.backend.requestOperatorTxSwitch(false);
        }
        {
            Session r(kTcid);                                            // AetherSDR restarted
            r.backend.configureSettingsScope(here, {});
            QVERIFY(r.connectNow());
            QCOMPARE(r.slices.first().at(1).value<SliceDelta>().txSlice.value(), false);  // never shown on
            r.backend.setKeying(true, auth.operation);
            QCOMPARE(r.failures.count(), 1);
            QTest::qWait(100);
            QVERIFY(r.sent().isEmpty());
        }
        {
            Session r(kTcid);
            r.backend.configureSettingsScope(there, {});                 // another radio has its own
            QVERIFY(r.connectNow());
            QCOMPARE(r.slice(&SliceDelta::txSlice).value(), true);
        }
        {
            Session r(kTcid);
            r.backend.configureSettingsScope(here, {});
            QVERIFY(r.connectNow());
            (void)r.backend.requestOperatorTxSwitch(true);
        }
        Session r(kTcid);
        r.backend.configureSettingsScope(here, {});
        QVERIFY(r.connectNow());
        QCOMPARE(r.slice(&SliceDelta::txSlice).value(), true);           // turned on: stays on
    }

    void transmitSwitchEndsWhatIsOnTheAir()
    {
        Session r(kOpenX, 400);
        QVERIFY(r.connectNow());
        TxTestAuthority auth;
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(r.sent(), QStringList{kKey});
        r.say("trx:0,true;");
        r.socket->sendBinaryMessage(askFrame(512));
        QTRY_COMPARE(r.binary.size(), 1);
        (void)r.backend.requestOperatorTxSwitch(false);
        QTRY_COMPARE(r.sent(), (QStringList{kKey, kUnkey}));
        QCOMPARE(r.failures.count(), 1);
        r.socket->sendBinaryMessage(askFrame(512));
        QTest::qWait(100);
        QCOMPARE(r.binary.size(), 1);                                    // no more audio either
        r.say("trx:0,false;");
        QTRY_COMPARE(r.transmit(&TransmitDelta::mox).value(), false);

        (void)r.backend.requestOperatorTxSwitch(true);
        QVERIFY(r.backend.sendCwText(QStringLiteral("CQ CQ"), auth.operation).isEmpty());
        QTRY_COMPARE(r.sent().last(), QStringLiteral("cw_macros:0,CQ CQ;"));
        (void)r.backend.requestOperatorTxSwitch(false);
        QTRY_COMPARE(r.sent().last(), QStringLiteral("cw_macros_stop;"));
    }

    // No unkey can reach the radio then: the operator has to be told.
    void aLinkLostWhileTransmittingIsSaid()
    {
        enum When { Receiving, Keyed, UnkeyNotConfirmed, OverIsOver };
        for (const When when : {Receiving, Keyed, UnkeyNotConfirmed, OverIsOver}) {
            Session r(kTcid);
            QVERIFY(r.connectNow());
            TxTestAuthority auth;
            if (when != Receiving) {
                r.backend.setKeying(true, auth.operation);
                r.say("trx:0,true;");
                QTRY_COMPARE(r.transmit(&TransmitDelta::mox).value_or(false), true);
            }
            if (when == UnkeyNotConfirmed || when == OverIsOver) { r.backend.setKeying(false, auth.operation); }
            if (when == OverIsOver) {
                r.say("trx:0,false;");
                QTRY_COMPARE(r.transmit(&TransmitDelta::mox).value_or(true), false);
            }
            const bool warned = when == Keyed || when == UnkeyNotConfirmed;
            r.socket->dropLink();
            QTRY_COMPARE(r.errorSpy.count(), 1);
            QCOMPARE(r.errorSpy.first().at(0).toString().contains(QStringLiteral("back on receive")), warned);
        }
    }

    void nothingIsKeyedWhileTheRadioIsInSplit()
    {
        QString greeting = kTcid;
        greeting.replace(QStringLiteral("start;ready;"), QStringLiteral("split_enable:0,true;cw_macros_speed:20;start;ready;"));
        greeting.replace(QStringLiteral("modulation:0,usb;"), QStringLiteral("modulation:0,cw;"));
        Session r(greeting);
        QVERIFY(r.connectNow());
        TxTestAuthority auth;
        r.backend.setKeying(true, auth.operation);
        QCOMPARE(r.failures.count(), 1);
        QVERIFY(r.failures.last().at(0).toString().contains(QStringLiteral("split")));
        r.backend.setTune(true, 10, auth.operation);
        QCOMPARE(r.failures.count(), 2);
        QVERIFY(!r.backend.sendCwText(QStringLiteral("CQ"), auth.operation).isEmpty());
        QTest::qWait(100);
        QVERIFY(r.sent().isEmpty());
        r.backend.setKeying(false, auth.operation);                      // an unkey is never gated
        QTRY_COMPARE(r.sent(), QStringList{kUnkey});
        r.say("split_enable:0,false;vfo:0,0,14075000;");
        QTRY_COMPARE(r.slice(&SliceDelta::frequency).value_or(0.0), 14.075);
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(r.sent().last(), kKey);
    }

    void tuneStartsAndStops()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        r.say("tune_drive:0,30;");
        QTRY_COMPARE(r.transmit(&TransmitDelta::tunePower).value_or(-1), 30);
        TxTestAuthority auth;
        r.backend.setTune(true, 10, auth.operation);
        QTRY_COMPARE(r.sent(), (QStringList{"tune_drive:0,10;", "tune:0,true;"}));   // the power first
        r.say("tune_drive:0,10;tune:0,true;trx:0,true;");
        QTRY_COMPARE(r.transmit(&TransmitDelta::tune).value_or(false), true);
        r.backend.setTxPower(50);                                        // no setting on the air
        r.backend.setKeying(true, auth.operation);
        QCOMPARE(r.failures.count(), 1);
        QTest::qWait(100);
        QCOMPARE(r.sent().size(), 2);
        r.backend.setTune(false, 10, auth.operation);
        QTRY_COMPARE(r.sent().mid(2), (QStringList{"tune:0,false;", kUnkey}));
        r.say("tune:0,false;trx:0,false;");
        QTRY_COMPARE(r.transmit(&TransmitDelta::tune).value_or(true), false);
        QCOMPARE(r.failures.count(), 1);                                 // our own stop is no failure
    }

    void tuneEndsAtItsLimit()
    {
        Session r(kTcid);
        r.request.params.insert(QStringLiteral("tci.tuneLimitMs"), 600);
        QVERIFY(r.connectNow());
        TxTestAuthority auth;
        r.backend.setTune(true, 10, auth.operation);
        QTRY_COMPARE(r.sent(), QStringList{"tune:0,true;"});
        r.say("tune:0,true;trx:0,true;");
        QTRY_COMPARE_WITH_TIMEOUT(r.sent().mid(1), (QStringList{"tune:0,false;", kUnkey}), 1500);
        QCOMPARE(r.failures.count(), 1);
        QCOMPARE(r.transmit(&TransmitDelta::tune).value_or(true), false);
        QCOMPARE(TciClientBackend::kTuneLimitMs, 15000);
    }

    void tuneIsStoppedWhenTheSessionOrTheSwitchEndsIt()
    {
        for (const bool bySwitch : {true, false}) {
            Session r(kTcid);
            QVERIFY(r.connectNow());
            TxTestAuthority auth;
            r.backend.setTune(true, 10, auth.operation);
            QTRY_COMPARE(r.sent(), QStringList{"tune:0,true;"});
            r.say("tune:0,true;trx:0,true;");
            QTRY_COMPARE(r.transmit(&TransmitDelta::tune).value_or(false), true);
            if (bySwitch) {
                (void)r.backend.requestOperatorTxSwitch(false);
            } else {
                r.backend.disconnectRadio();
            }
            QTRY_VERIFY(r.sent().size() >= 3);
            QCOMPARE(r.sent().mid(1, 2), (QStringList{"tune:0,false;", kUnkey}));
            if (!bySwitch) { continue; }
            r.say("tune:0,false;trx:0,false;");
            QTest::qWait(50);
            const auto before = r.sent().size();
            r.backend.setTune(true, 10, auth.operation);                 // off means off
            QTest::qWait(100);
            QCOMPARE(r.sent().size(), before);
        }
    }

    // The dongle itself is rtl_pan_feed_test's; here, that the radio offers it and that a
    // setup nobody finished starts nothing.
    void aSecondReceiverIsOfferedForThePan()
    {
        if (!rtl::RtlPanFeed::available()) { QSKIP("built without librtlsdr"); }
        Session r(kTcid);
        QVERIFY(r.connectNow());
        const PanSpectrumSource offered = *r.backend.capabilities().panSpectrumSource;
        QVERIFY(!offered.kind.isEmpty() && offered.name.isEmpty() && !offered.live);
        r.warnings.clear();
        r.backend.invokeExtension(QStringLiteral("tci"), QStringLiteral("rtl.show"), 0, QVariantMap{});
        QCOMPARE(r.warnings.count(), 1);
        QCOMPARE(*r.backend.capabilities().panSpectrumSource, offered);
        QVERIFY(r.sent().isEmpty());
    }

    void kiwiRowIsPlacedByFrequency()
    {
        QVector<float> row(1000, -120.0f);                               // 14.0 to 14.1 MHz, 100 Hz a bin
        row[740] = -60.0f;                                               // 14.07405 MHz
        const auto seen = KiwiPanFeed::acrossView(row, 14.0, 14.1, 14.050, 14.098, 480);
        QCOMPARE(seen.size(), 480);
        const auto peak = std::max_element(seen.cbegin(), seen.cend());
        QCOMPARE(static_cast<int>(peak - seen.cbegin()), 240);
        QCOMPARE(*peak, -60.0f);
        // Beside the row there is no data; a row for another band is no frame at all.
        const auto edge = KiwiPanFeed::acrossView(row, 14.0, 14.1, 14.050, 14.150, 100);
        QCOMPARE(edge.first(), -120.0f);
        QCOMPARE(edge.last(), KiwiPanFeed::kNoDataDbm);
        QVERIFY(KiwiPanFeed::acrossView(row, 14.0, 14.1, 7.0, 7.1, 100).isEmpty());
    }

    void kiwiGivesThePanASpectrumAndNothingElse()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        TxTestAuthority auth;
        QSignalSpy frames(&r.backend, &IRadioBackend::spectrumFrameReady);
        QVERIFY(r.backend.capabilities().panWithoutSpectrum);
        QVERIFY(r.backend.capabilities().panSpectrumSource->name.isEmpty());
        // The client's signals are raised here, before its first look at the network returns.
        const auto show = [&r] {
            r.backend.invokeExtension(QStringLiteral("tci"), QStringLiteral("kiwi.show"), 0,
                                      QVariantMap{{QStringLiteral("name"), QStringLiteral("Near")},
                                                  {QStringLiteral("endpoint"), QStringLiteral("127.0.0.1:1")}});
            return r.backend.findChild<KiwiSdrClient*>();
        };
        r.slices.clear();
        r.meters.clear();
        auto* kiwi = show();
        QVERIFY(kiwi);
        QCOMPARE(r.backend.capabilities().panSpectrumSource->name, QStringLiteral("Near"));
        QVERIFY(!r.backend.capabilities().panSpectrumSource->live);

        emit kiwi->stateChanged(KiwiSdrClient::State::Connected, {});
        emit kiwi->waterfallRowReady(QStringLiteral("0"), QVector<float>(1024, -100.0f), 14.0, 14.2, 1);
        QCOMPARE(frames.count(), 1);
        QVERIFY(r.backend.capabilities().panSpectrumSource->live);
        QVERIFY(!r.backend.capabilities().panWithoutSpectrum);

        // What the Kiwi measures goes nowhere.
        KiwiSdrProtocol::MeterReading reading;
        reading.valid = reading.hasDbm = true;
        reading.dbm = -40.0f;
        emit kiwi->meterReadingReady(reading);
        QCOMPARE(r.meters.count(), 0);
        QCOMPARE(r.slices.count(), 0);

        // Transmit is the radio's: the operator hears the frequency there.
        r.backend.setKeying(true, auth.operation);
        QTRY_VERIFY(r.sent().contains(kKey));
        QCOMPARE(r.failures.count(), 0);
        r.backend.setKeying(false, auth.operation);
        QTRY_VERIFY(r.sent().contains(kUnkey));

        // Full: another user's view is not ours, so it ends, and says so until dismissed.
        emit kiwi->stateChanged(KiwiSdrClient::State::Camping, {});
        QVERIFY(r.backend.capabilities().panWithoutSpectrum);
        QVERIFY(!r.backend.capabilities().panSpectrumSource->status.isEmpty());
        QTRY_VERIFY(!r.backend.findChild<KiwiSdrClient*>());             // the ended one is gone
        r.backend.invokeExtension(QStringLiteral("tci"), QStringLiteral("kiwi.hide"), 0);
        QVERIFY(r.backend.capabilities().panSpectrumSource->name.isEmpty());
    }

    void kiwiEndsWithTheSession()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        r.backend.invokeExtension(QStringLiteral("tci"), QStringLiteral("kiwi.show"), 0,
                                  QVariantMap{{QStringLiteral("name"), QStringLiteral("Near")},
                                              {QStringLiteral("endpoint"), QStringLiteral("127.0.0.1:1")}});
        QPointer<KiwiSdrClient> kiwi = r.backend.findChild<KiwiSdrClient*>();
        QVERIFY(kiwi);
        r.backend.disconnectRadio();
        QTRY_VERIFY(!kiwi);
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

int main(int argc, char** argv)
{
    // The transmit switch is saved: never into the real settings.
    TestSettingsProfile profile(QStringLiteral("tci-client-backend"));
    QCoreApplication app(argc, argv);
    AppSettings::instance().load();
    TciClientBackendTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "tci_client_backend_test.moc"
