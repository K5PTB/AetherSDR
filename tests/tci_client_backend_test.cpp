// TciClientBackend (family "tci") with an injected transport: no socket and no peer. The
// greetings are input data, as tcid (2026-12-27) and the Xiegu X6200's OpenX6X00 firmware
// send them. Pins:
//  - connected() once, after `ready` with a frequency and a mode, then capabilities, pan,
//    slice; a server without them is an error that says which part is missing;
//  - a setter sends one TCI 2.1 command, the model moves only on the server's report, and
//    a request that is not taken is undone after the settle time and never before;
//  - each server gets its own filter form back;
//  - transmit: one start per key, never retried; taken only when the server asks for audio
//    (or reports trx without audio); an unkey is never gated.
#include "TestSettingsProfile.h"
#include "TxTestAuthority.h"
#include "core/AppSettings.h"
#include "core/TciOwnListeners.h"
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

    void receiveOnlyServerOffersNoTransmit()
    {
        QString greeting = kTcid;
        greeting.replace(QStringLiteral("receive_only:false"), QStringLiteral("receive_only:true"));
        greeting.remove(kAudioLines);
        Session r(greeting);
        r.backend.connectRadio(r.request);
        QTRY_COMPARE(r.connectedSpy.count(), 1);
        QTRY_VERIFY(!r.received.isEmpty());
        QTest::qWait(100);
        QCOMPARE(r.received, QStringList{"rx_sensors_enable:true,100;"});    // no audio described, none asked for
        QVERIFY(!r.backend.capabilities().canTransmit);
        QVERIFY(r.backend.capabilities().panWithoutSpectrum); // or the connecting overlay never ends
        TxTestAuthority auth;
        r.backend.setKeying(true, auth.operation);
        QCOMPARE(r.failures.count(), 1);
        QTest::qWait(100);
        QCOMPARE(r.received.size(), 1);
    }

    // The empty pan zooms as a view only: centred on the dial, nothing sent.
    void theEmptyPanZoomsWithoutTheServer()
    {
        Session r(kTcid);
        QSignalSpy pans(&r.backend, &IRadioBackend::panCenterBandwidthChanged);
        QSignalSpy limits(&r.backend, &IRadioBackend::panBandwidthLimitsChanged);
        QVERIFY(r.connectNow());
        QTest::qWait(100);
        QCOMPARE(limits.count(), 1);
        QCOMPARE(limits.last().at(2).toDouble(), 4.0);
        QVERIFY(r.backend.capabilities().panDisplayControl->localSpan);
        QVERIFY(r.backend.capabilities().panDisplayControl->declaresSpan());
        const double dial = pans.last().at(1).toDouble();
        QCOMPARE(pans.last().at(2).toDouble(), 0.048);
        const auto sent = r.received;
        const QString pan = pans.last().at(0).toString();
        const auto ask = [&](std::optional<double> centre, std::optional<double> width) {
            PanGeometryRequest g;
            g.centerMhz = centre;
            g.bandwidthMhz = width;
            pans.clear();
            QCOMPARE(r.backend.requestPanDisplay(pan, {}, {PanDisplayField::Geometry, g}), ReceiveDispatch::Dispatched);
            QTRY_COMPARE(pans.count(), 1);
            QCOMPARE(pans.last().at(1).toDouble(), dial);
        };
        ask({}, 0.35);
        QCOMPARE(pans.last().at(2).toDouble(), 0.35);
        ask(dial + 0.1, 0.5);                  // a zoom at the pointer
        QCOMPARE(pans.last().at(2).toDouble(), 0.5);
        ask(dial + 0.1, {});                   // a drag
        QCOMPARE(pans.last().at(2).toDouble(), 0.5);
        ask({}, 50.0);
        QCOMPARE(pans.last().at(2).toDouble(), 4.0);
        QTest::qWait(100);
        QCOMPARE(r.received, sent);
        // The width stays when the radio is retuned; on a low band it ends at 0 Hz.
        r.say("vfo:0,0,1000000;");
        QTRY_COMPARE(pans.last().at(1).toDouble(), 1.0);
        QCOMPARE(pans.last().at(2).toDouble(), 2.0);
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

    // What is missing decides what the operator is told.
    void incompleteServersNeverConnect_data()
    {
        QTest::addColumn<QString>("greeting");
        QTest::addColumn<QString>("says");
        QTest::newRow("silent") << QString() << "did not greet";
        QTest::newRow("no radio") << "device:Dummy;start;ready;" << "no frequency and mode";
    }
    void incompleteServersNeverConnect()
    {
        QFETCH(QString, greeting);
        QFETCH(QString, says);
        Session r(greeting);
        r.request.params.insert(QStringLiteral("tci.connectTimeoutMs"), 400);
        r.backend.connectRadio(r.request);
        QTRY_COMPARE(r.errorSpy.count(), 1);
        QVERIFY2(r.errorSpy.first().at(0).toString().contains(says), qPrintable(r.errorSpy.first().at(0).toString()));
        QCOMPARE(r.connectedSpy.count(), 0);
        QCOMPARE(r.disconnectedSpy.count(), 0);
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

    void draggingIsCoalescedAndHeld()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        r.slices.clear();
        for (int i = 1; i <= 20; ++i) { r.backend.setSliceFrequency(0, 14074000.0 + i * 10); }
        QTRY_COMPARE(r.sent(), (QStringList{"vfo:0,0,14074010;", "vfo:0,0,14074200;"}));
        r.say("vfo:0,0,14074010;");                                      // the first answer, already old
        QTest::qWait(100);
        QCOMPARE(r.slices.count(), 0);
        r.say("vfo:0,0,14074200;");
        QTRY_COMPARE(r.slices.count(), 1);
    }

    void refusedRequestsAreUndoneAfterTheSettleTime()
    {
        Session r(kTcid, 400);
        QVERIFY(r.connectNow());
        r.slices.clear();
        r.backend.setSliceFrequency(0, 14080000.0);
        QTest::qWait(250);
        QCOMPARE(r.slices.count(), 0);
        QTRY_COMPARE(r.slices.count(), 1);
        QVERIFY(std::abs(*r.slice(&SliceDelta::frequency) - 14.074) < 1e-9);
        QCOMPARE(r.warnings.count(), 1);
        r.backend.setSliceMode(0, QStringLiteral("CW"));
        QTest::qWait(600);
        QCOMPARE(r.slice(&SliceDelta::mode).value(), QStringLiteral("USB"));
        QCOMPARE(r.warnings.count(), 1);                                 // said once
        // A late answer is the server's state all the same.
        r.say("modulation:0,cw;");
        QTRY_COMPARE(r.slice(&SliceDelta::mode).value(), QStringLiteral("CW"));
        // A mode the server does not list is not asked for.
        const auto before = r.sent().size();
        r.backend.setSliceMode(0, QStringLiteral("DIGU"));
        QTest::qWait(100);
        QCOMPARE(r.sent().size(), before);
    }

    // The UI sends a mode and its filter together. The filter waits for the mode and for
    // the server's own edges in it, which show the form to answer in.
    void filterFollowsTheModeInTheServersForm()
    {
        Session r(kOpenX);
        QVERIFY(r.connectNow());
        QCOMPARE(r.slice(&SliceDelta::filterLow).value(), -400);
        QCOMPARE(r.slice(&SliceDelta::filterHigh).value(), 400);
        r.backend.setSliceFilter(0, -250, 250);
        QTRY_COMPARE(r.sent(), QStringList{"rx_filter_band:0,450,950;"});
        r.say("rx_filter_band:0,450,950;");
        QTRY_COMPARE(r.slice(&SliceDelta::filterLow).value(), -250);

        r.backend.setSliceMode(0, QStringLiteral("AM"));
        r.backend.setSliceFilter(0, -3000, 3000);
        QTRY_COMPARE(r.sent().size(), 2);
        QTest::qWait(100);
        QCOMPARE(r.sent().value(r.sent().size() - 1), QStringLiteral("modulation:0,am;"));
        r.say("modulation:0,am;");
        QTest::qWait(100);
        QCOMPARE(r.sent().size(), 2);                                    // the CW edges say nothing about AM
        r.say("rx_filter_band:0,0,4000;");
        QTRY_COMPARE(r.sent().value(r.sent().size() - 1), QStringLiteral("rx_filter_band:0,0,3000;"));
        r.say("rx_filter_band:0,0,3000;");
        QTRY_COMPARE(r.slice(&SliceDelta::filterHigh).value(), 3000);
        QCOMPARE(r.slice(&SliceDelta::filterLow).value(), -3000);

        // A sideband mode has one form: no wait for the edges.
        r.backend.setSliceMode(0, QStringLiteral("LSB"));
        r.backend.setSliceFilter(0, -2800, -200);
        r.say("modulation:0,lsb;");
        QTRY_COMPARE(r.sent().value(r.sent().size() - 1), QStringLiteral("rx_filter_band:0,-2800,-200;"));
    }

    void filterGoesOutWhenTheServerSendsNoNewEdges()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        r.backend.setSliceMode(0, QStringLiteral("CW"));
        r.backend.setSliceFilter(0, -200, 200);
        r.say("modulation:0,cw;");
        QTRY_COMPARE_WITH_TIMEOUT(r.sent().size(), 2, TciClientBackend::kFilterFormWaitMs + 1000);
        QVERIFY(r.sent().value(r.sent().size() - 1).startsWith(QLatin1String("rx_filter_band:0,")));
    }

    // tcid can set only a width: it answers with edges of its own, sometimes after
    // repeating the old ones. Shown soon, not after the whole settle time.
    void anAdjustedFilterIsShownSoon()
    {
        Session r(kTcid, 5000);
        QVERIFY(r.connectNow());
        r.backend.setSliceFilter(0, 300, 2100);
        QTRY_COMPARE(r.sent().size(), 1);
        r.slices.clear();
        r.say("rx_filter_band:0,300,2700;");                             // the old value once more
        QTest::qWait(TciClientBackend::kAdjustedMs + 200);
        QCOMPARE(r.slices.count(), 0);
        r.say("rx_filter_band:0,600,2400;");
        QTRY_COMPARE_WITH_TIMEOUT(r.slices.count(), 1, 1500);
        QCOMPARE(r.slice(&SliceDelta::filterLow).value(), 600);
        QCOMPARE(r.slice(&SliceDelta::filterHigh).value(), 2400);
        // A newer request keeps the answer to the one before off the screen.
        r.backend.setSliceFilter(0, 300, 1800);
        r.say("rx_filter_band:0,500,2300;");
        QTest::qWait(100);
        r.backend.setSliceFilter(0, 300, 1500);
        QTest::qWait(TciClientBackend::kAdjustedMs + 200);
        QCOMPARE(r.slices.count(), 1);
        r.say("rx_filter_band:0,300,1500;");
        QTRY_COMPARE(r.slice(&SliceDelta::filterHigh).value(), 1500);
        QCOMPARE(r.warnings.count(), 0);
    }

    void agcAndPower()
    {
        Session r(kTcid, 5000);
        QVERIFY(r.connectNow());
        r.backend.setSliceAgc(0, QStringLiteral("fast"), 0);
        QTRY_COMPARE(r.sent(), QStringList{"agc_mode:0,fast;"});
        r.say("agc_mode:0,fast;");
        QTRY_COMPARE(r.slice(&SliceDelta::agcMode).value(), QStringLiteral("fast"));
        r.backend.setSliceAgc(0, QStringLiteral("med"), 0);
        QTRY_COMPARE(r.sent().value(r.sent().size() - 1), QStringLiteral("agc_mode:0,normal;"));

        TransmitControlRequest power;
        power.field = TransmitControlRequest::Field::RfPower;
        power.value = 45;
        QCOMPARE(r.backend.requestTransmitControl(power), ReceiveDispatch::Dispatched);
        QTRY_COMPARE(r.sent().value(r.sent().size() - 1), QStringLiteral("drive:0,45;"));
        r.say("drive:0,40;");                                            // the most this radio gives
        QTRY_COMPARE_WITH_TIMEOUT(r.transmit(&TransmitDelta::rfPower).value(), 40, 1500);
        power.field = TransmitControlRequest::Field::TunePower;
        QCOMPARE(r.backend.requestTransmitControl(power), ReceiveDispatch::Unsupported);
    }

    void ritWithSeparateOnAndOffset()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        SliceControlRequest rit;
        rit.field = SliceControlRequest::Field::Rit;
        rit.value = IncrementalTuning{true, 120};
        QCOMPARE(r.backend.requestSliceControl(0, rit), ReceiveDispatch::Dispatched);
        QTRY_COMPARE(r.sent(), (QStringList{"rit_offset:0,120;", "rit_enable:0,true;"}));
        r.slices.clear();
        r.say("rit_offset:0,120;");
        QTest::qWait(100);
        QCOMPARE(r.slices.count(), 0);                                   // half of it
        r.say("rit_enable:0,true;");
        QTRY_COMPARE(r.slice(&SliceDelta::ritOn).value_or(false), true);
        QCOMPARE(r.slice(&SliceDelta::ritFreq).value(), 120);
        rit.field = SliceControlRequest::Field::Xit;
        rit.value = IncrementalTuning{false, -50};
        QTest::qWait(60);
        r.backend.requestSliceControl(0, rit);
        QTRY_COMPARE(r.sent().value(r.sent().size() - 1), QStringLiteral("xit_offset:0,-50;"));  // still off: only the offset
    }

    // OpenX6X00 has one RIT value, 0 = off: it forgets the offset, and On brings it back.
    void ritOnAServerThatForgetsTheOffset()
    {
        Session r(kOpenX);
        QVERIFY(r.connectNow());
        r.say("rit_enable:0,true;rit_offset:0,300;");
        QTRY_COMPARE(r.slice(&SliceDelta::ritFreq).value_or(0), 300);
        SliceControlRequest rit;
        rit.field = SliceControlRequest::Field::Rit;
        rit.value = IncrementalTuning{false, 300};
        r.backend.requestSliceControl(0, rit);
        QTRY_COMPARE(r.sent(), QStringList{"rit_enable:0,false;"});
        r.say("rit_enable:0,false;rit_offset:0,0;");
        QTRY_COMPARE(r.slice(&SliceDelta::ritFreq).value(), 0);
        QCOMPARE(r.slice(&SliceDelta::ritOn).value(), false);
        QTest::qWait(60);
        rit.value = IncrementalTuning{true, 0};
        r.backend.requestSliceControl(0, rit);
        QTRY_COMPARE(r.sent().mid(1), (QStringList{"rit_offset:0,300;", "rit_enable:0,true;"}));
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
        QCOMPARE(r.backend.finishTxAudio(auth.context), 13);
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

    // trx true may be the operator at the radio: with no request for audio our key was not taken.
    void trxAloneDoesNotConfirmAKeyWithAudio()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        TxTestAuthority auth;
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(r.sent(), QStringList{kKey});
        r.say("trx:0,true;");
        QTRY_COMPARE_WITH_TIMEOUT(r.failures.count(), 1, TciClientBackend::kKeyConfirmMs + 1000);
        QTRY_COMPARE(r.sent(), (QStringList{kKey, kUnkey}));             // withdrawn, not repeated
    }

    void controlOnlyServerIsKeyedWithoutAudio()
    {
        QString greeting = kTcid;
        greeting.remove(kAudioLines);
        Session r(greeting);
        r.backend.connectRadio(r.request);
        QTRY_COMPARE(r.connectedSpy.count(), 1);
        QTRY_COMPARE(r.received.size(), 2);                              // the two sensor requests
        TxTestAuthority auth;
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(r.received.size(), 3);
        QCOMPARE(r.received.last(), QStringLiteral("trx:0,true;"));
        r.say("trx:0,true;");
        QTest::qWait(TciClientBackend::kKeyConfirmMs + 300);
        QCOMPARE(r.failures.count(), 0);
        r.say("trx:0,false;");
        QTRY_COMPARE(r.failures.count(), 1);                             // the radio ended it
        QVERIFY(r.failures.first().at(0).toString().contains(QLatin1String("ended")));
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

    // Keyed again before the radio is back from the over before: that over's trx false is
    // not a refusal of the new one.
    void quickRekeyIsNotReadAsRefused()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        TxTestAuthority auth;
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(r.sent().size(), 1);
        r.say("trx:0,true;");
        r.socket->sendBinaryMessage(askFrame(512));
        QTRY_COMPARE(r.binary.size(), 1);
        r.backend.setKeying(false, auth.operation);
        r.backend.setKeying(true, auth.operation);
        QTRY_COMPARE(r.sent(), (QStringList{kKey, kUnkey, kKey}));
        r.say("trx:0,false;");
        r.say("trx:0,true;");
        r.socket->sendBinaryMessage(askFrame(512));
        QTRY_COMPARE(r.binary.size(), 2);
        QCOMPARE(r.failures.count(), 0);
        r.say("trx:0,false;");
        QTRY_COMPARE(r.failures.count(), 1);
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

    void cwTextThroughTheRadiosKeyer()
    {
        Session r(kOpenX, 400);
        QVERIFY(r.connectNow());
        TxTestAuthority auth;
        QVERIFY(r.backend.capabilities().hasRadioSideCwKeyer);
        QCOMPARE(r.transmit(&TransmitDelta::cwSpeed).value(), 20);
        QVERIFY(r.backend.sendCwText(QStringLiteral("DE K5PTB"), auth.operation).isEmpty());
        QVERIFY(r.backend.sendCwText(QStringLiteral(" "), auth.operation).isEmpty());     // waits for text
        QVERIFY(r.backend.sendCwText(QStringLiteral("K"), auth.operation).isEmpty());
        QTRY_COMPARE(r.sent(), (QStringList{"cw_macros:0,DE K5PTB;", "cw_macros:0, K;"}));
        // Keyed whole: the back-to-receive comes before the end, and is no refusal.
        r.say("trx:0,true;");
        QTRY_COMPARE(r.transmit(&TransmitDelta::mox).value(), true);
        r.say("trx:0,false;");
        QTest::qWait(TciClientBackend::kCwRefusalWaitMs + 200);
        QCOMPARE(r.failures.count(), 0);
        r.say("cw_macros_empty:0;");
        QTest::qWait(50);
        // Refused: trx false and nothing after it.
        QVERIFY(r.backend.sendCwText(QStringLiteral("TEST"), auth.operation).isEmpty());
        r.say("trx:0,false;");
        QTRY_COMPARE(r.failures.count(), 1);
        r.backend.abortCwText(auth.operation);
        QTRY_COMPARE(r.sent().value(r.sent().size() - 1), QStringLiteral("cw_macros_stop;"));
        r.say("modulation:0,usb;");
        QTRY_COMPARE(r.slice(&SliceDelta::mode).value(), QStringLiteral("USB"));
        QVERIFY(!r.backend.sendCwText(QStringLiteral("CQ"), auth.operation).isEmpty());
    }

    void noiseControlsFollowTheServer()
    {
        QString greeting = kTcid;
        greeting.replace(QStringLiteral("start;ready;"),
                         QStringLiteral("rx_nb_enable:0,false;rx_nr_enable:0,true;rx_nf_enable:0,false;start;ready;"));
        Session r(greeting, 1500);
        QVERIFY(r.connectNow());
        using F = ReceiveDspControl::Feature;
        const auto dsp = [&r] { return *r.backend.capabilities().receiveDspControl; };
        QVERIFY(dsp().features.contains(F::Nb) && dsp().features.contains(F::Nr) && dsp().features.contains(F::ManualNotch));
        QVERIFY(!dsp().features.contains(F::Anf));                       // the server left it out
        QVERIFY(!dsp().takesLevel(F::Nr));
        QCOMPARE(r.slice(&SliceDelta::nr), std::optional<bool>(true));
        QCOMPARE(r.slice(&SliceDelta::nb), std::optional<bool>(false));

        SliceDspRequest want;
        want.feature = SliceDspRequest::Feature::Nb;
        want.enabled = true;
        QCOMPARE(r.backend.requestSliceDsp(0, want), ReceiveDispatch::Dispatched);
        QTRY_COMPARE(r.sent(), QStringList{"rx_nb_enable:0,true;"});
        QCOMPARE(r.slice(&SliceDelta::nb), std::optional<bool>(false));               // not before the server says so
        r.say("rx_nb_enable:0,true;");
        QTRY_COMPARE(r.slice(&SliceDelta::nb), std::optional<bool>(true));

        // The radio refuses: its real state is the answer, shown soon.
        want.feature = SliceDspRequest::Feature::Mn;
        r.backend.requestSliceDsp(0, want);
        QTRY_COMPARE(r.sent().last(), QStringLiteral("rx_nf_enable:0,true;"));
        r.slices.clear();
        r.say("rx_nf_enable:0,false;");
        QTRY_COMPARE_WITH_TIMEOUT(r.slices.count(), 1, 1000);
        QCOMPARE(r.slice(&SliceDelta::mn), std::optional<bool>(false));

        // Switched at the radio; one reported later is offered then; no level goes out.
        r.say("rx_nr_enable:0,false;");
        QTRY_COMPARE(r.slice(&SliceDelta::nr), std::optional<bool>(false));
        want.feature = SliceDspRequest::Feature::Anf;
        QCOMPARE(r.backend.requestSliceDsp(0, want), ReceiveDispatch::Unsupported);
        r.say("rx_anf_enable:0,true;");
        QTRY_VERIFY(dsp().features.contains(F::Anf));
        QTRY_COMPARE(r.slice(&SliceDelta::anf), std::optional<bool>(true));
        want.field = SliceDspRequest::Field::Level;
        QCOMPARE(r.backend.requestSliceDsp(0, want), ReceiveDispatch::Unsupported);
        QCOMPARE(r.sent().size(), 2);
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

    void lockSquelchAndVolumeFollowTheServer()
    {
        QString greeting = kTcid;
        greeting.replace(QStringLiteral("start;ready;"),
                         QStringLiteral("lock:0,false;sql_enable:0,false;volume:-20;start;ready;"));
        Session r(greeting);
        QSignalSpy locks(&r.backend, &IRadioBackend::radioDialLockChanged);
        QSignalSpy radio(&r.backend, &IRadioBackend::radioChanged);
        QVERIFY(r.connectNow());
        const auto caps = [&r] { return r.backend.capabilities(); };
        QVERIFY(caps().hasRadioDialLock && caps().lineoutControl && !caps().lineoutControl->mute);
        QVERIFY(caps().radioSetupControl && caps().radioSetupControl->supports(RadioSetupField::LineoutGain));
        QVERIFY(caps().squelchControl && caps().squelchControl->enable);
        QVERIFY(!caps().squelchControl->level);                 // on and off only
        QCOMPARE(locks.last().at(0).toBool(), false);
        QCOMPARE(radio.last().at(0).value<RadioDelta>().lineoutGain, std::optional<int>(10));

        QCOMPARE(r.backend.requestSliceLock(0, true), ReceiveDispatch::Dispatched);
        QTRY_COMPARE(r.sent(), QStringList{"lock:0,true;"});
        QCOMPARE(locks.count(), 1);                                      // not before the server says so
        r.say("lock:0,true;");
        QTRY_COMPARE(locks.last().at(0).toBool(), true);

        SliceSquelchRequest sql;
        sql.enabled = true;
        sql.level = 50;
        QCOMPARE(r.backend.requestSliceSquelch(0, sql), ReceiveDispatch::Dispatched);
        QTRY_COMPARE(r.sent().last(), QStringLiteral("sql_enable:0,true;"));
        QCOMPARE(r.sent().size(), 2);                                    // no level to a server without one
        r.say("sql_enable:0,true;sql_level:0,-140;");
        QTRY_VERIFY(caps().squelchControl->level);
        QTRY_COMPARE(r.slice(&SliceDelta::squelchOn), std::optional<bool>(true));
        QCOMPARE(r.slice(&SliceDelta::squelchLevel), std::optional<int>(0));
        (void)r.backend.requestSliceSquelch(0, sql);
        QTRY_COMPARE(r.sent().last(), QStringLiteral("sql_level:0,-70;"));
        r.say("sql_level:0,-70;");
        QTRY_COMPARE(r.slice(&SliceDelta::squelchLevel), std::optional<int>(50));

        r.backend.setLineoutGain(50);
        QTRY_COMPARE(r.sent().last(), QStringLiteral("volume:-6;"));
        r.say("volume:-6;");
        QTRY_COMPARE(radio.last().at(0).value<RadioDelta>().lineoutGain, std::optional<int>(50));
        r.backend.setLineoutGain(0);
        QTRY_COMPARE(r.sent().last(), QStringLiteral("volume:-60;"));

        // Mute is offered once the server has reported it.
        r.backend.setLineoutMute(true);
        QTest::qWait(100);
        QCOMPARE(r.sent().last(), QStringLiteral("volume:-60;"));
        r.say("mute:false;");
        QTRY_VERIFY(caps().lineoutControl->mute);
        QVERIFY(caps().radioSetupControl->supports(RadioSetupField::LineoutMute));
        r.backend.setLineoutMute(true);
        QTRY_COMPARE(r.sent().last(), QStringLiteral("mute:true;"));
        QCOMPARE(radio.last().at(0).value<RadioDelta>().lineoutMute, std::optional<bool>(false));
        r.say("mute:true;");
        QTRY_COMPARE(radio.last().at(0).value<RadioDelta>().lineoutMute, std::optional<bool>(true));
    }

    // Our own server and other servers share a default port. By name or by address, it is
    // refused before a word is sent.
    void ourOwnServerIsNotARadio()
    {
        TciOwnListeners::add(50001);
        Session r(kTcid);
        r.request.port = 0;                                              // the default
        r.backend.connectRadio(r.request);
        QTRY_COMPARE(r.errorSpy.count(), 1);
        QVERIFY(r.errorSpy.first().at(0).toString().contains(QStringLiteral("own TCI server")));
        QTest::qWait(50);
        QCOMPARE(r.connectedSpy.count(), 0);
        QVERIFY(r.received.isEmpty());
        TciOwnListeners::remove(50001);
        r.backend.connectRadio(r.request);                               // the server was stopped
        QTRY_COMPARE(r.connectedSpy.count(), 1);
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

    void controlsTheServerNeverReportedAreNotSent()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        QCOMPARE(r.backend.requestSliceLock(0, true), ReceiveDispatch::Unsupported);
        QCOMPARE(r.backend.requestSliceSquelch(0, SliceSquelchRequest{}), ReceiveDispatch::Unsupported);
        r.backend.setLineoutGain(50);
        r.backend.setLineoutMute(true);
        QCOMPARE(r.backend.requestTransmitControl({TransmitControlRequest::Field::TunePower, 10}),
                 ReceiveDispatch::Unsupported);
        QVERIFY(!r.backend.capabilities().transmitDriveControl->tunePowerSettable);
        QVERIFY(!r.backend.capabilities().squelchControl->enable);
        QTest::qWait(150);
        QVERIFY(r.sent().isEmpty());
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

    void tuneRefusedByTheServerIsSaid()
    {
        Session r(kTcid);
        QVERIFY(r.connectNow());
        TxTestAuthority auth;
        r.backend.setTune(true, 10, auth.operation);
        QTRY_COMPARE(r.sent(), QStringList{"tune:0,true;"});
        r.say("tune:0,false;");
        QTRY_COMPARE_WITH_TIMEOUT(r.failures.count(), 1, 1000);          // at once, not after the wait for a start
        QVERIFY(r.failures.last().at(0).toString().contains(QStringLiteral("refused")));
        QCOMPARE(r.transmit(&TransmitDelta::tune).value_or(true), false);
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
