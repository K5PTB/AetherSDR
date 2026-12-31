// FT8/FT4 over a TCI radio, end to end and in real time: the production Ft8TxController, RadioModel,
// AudioEngine pump and TciClientBackend against a stand-in TCI server on 127.0.0.1. No radio and no audio
// device. The server takes the key, asks for audio at the pace of its sound card and writes down what came.
//   ft8_tci_over_test [ft4|ft8] [digu|usb]     usb: the mode has to change at the key, the worst case
#include "TestSettingsProfile.h"
#include "core/AudioEngine.h"
#include "core/backends/IRadioBackend.h"
#include "core/backends/tci/TciClientProtocol.h"
#include "models/Ft8TxController.h"
#include "models/Ft8TxTiming.h"
#include "models/RadioModel.h"
#include "models/SliceModel.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QTimer>
#include <QWebSocket>
#include <QWebSocketServer>
#include <QtTest>

#include <cmath>
#include <cstdio>
#include <vector>

using namespace AetherSDR;

namespace {

int failures = 0;
void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) { ++failures; }
}
qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

constexpr int kAsk = 1024;          // samples per request, as tcid's 2048 at 48 kHz
constexpr int kKeyDelayMs = 80;     // a radio's time to key

class Server : public QObject {
public:
    explicit Server(const QString& mode) : m_mode(mode), m_server(QStringLiteral("t"), QWebSocketServer::NonSecureMode)
    {
        m_ask.setTimerType(Qt::PreciseTimer);
        m_ask.setInterval(5);
        connect(&m_ask, &QTimer::timeout, this, [this] {
            while (m_socket && asked * kAsk * 1000.0 / tci::kSampleRateHz <= double(nowMs() - airFrom)) {
                TciAudioHeader h{};
                h.sampleRate = tci::kSampleRateHz;
                h.format = tci::kFormatFloat32;
                h.length = kAsk;
                h.type = tci::kTypeTxChrono;
                h.channels = 1;
                m_socket->sendBinaryMessage(tci::encodeHeader(h));
                ++asked;
            }
        });
        m_server.listen(QHostAddress::LocalHost);
        connect(&m_server, &QWebSocketServer::newConnection, this, [this] {
            m_socket = m_server.nextPendingConnection();
            connect(m_socket, &QWebSocket::textMessageReceived, this, &Server::onText);
            connect(m_socket, &QWebSocket::binaryMessageReceived, this, [this](const QByteArray& frame) {
                const auto audio = tci::parseAudio(frame);
                if (audio && audio->type == tci::kTypeTxAudio) { played.insert(played.end(), audio->mono.begin(), audio->mono.end()); }
            });
            m_socket->sendTextMessage(QStringLiteral(
                "protocol:ExpertSDR3,2.1;device:Stand-in;receive_only:false;trx_count:1;channels_count:1;"
                "vfo_limits:100000,55000000;if_limits:0,0;modulations_list:lsb,usb,digl,digu,cw,am,fm;"
                "audio_samplerate:48000;audio_stream_sample_type:float32;audio_stream_channels:2;audio_stream_samples:2048;"
                "tx_stream_audio_buffering:50;vfo:0,0,14080000;modulation:0,%1;rx_filter_band:0,300,2700;"
                "drive:0,10;tx_enable:0,true;trx:0,false;tune:0,false;start;ready;").arg(m_mode));
        });
    }
    quint16 port() const { return m_server.serverPort(); }

    QStringList texts;               // every command, in order
    qint64 keyAt = 0, unkeyAt = 0;   // when the commands came
    int keys = 0, unkeysAfterKey = 0;
    qint64 airFrom = 0;              // the first sample's time on the air
    qint64 asked = 0;
    std::vector<float> played;

private:
    void onText(const QString& message)
    {
        for (const QString& part : message.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
            texts << part;
            if (part.startsWith(QLatin1String("trx:0,true"))) {
                ++keys;
                keyAt = nowMs();
                QTimer::singleShot(kKeyDelayMs, this, [this] {
                    m_socket->sendTextMessage(QStringLiteral("trx:0,true;"));
                    airFrom = nowMs();
                    asked = 0;
                    m_ask.start();
                });
            } else if (part == QLatin1String("trx:0,false")) {
                if (keyAt != 0 && unkeyAt == 0) { unkeyAt = nowMs(); }
                if (keyAt != 0) { ++unkeysAfterKey; }
                m_ask.stop();
                m_socket->sendTextMessage(QStringLiteral("trx:0,false;"));
            } else if (part.startsWith(QLatin1String("modulation:")) || part.startsWith(QLatin1String("rx_filter_band:"))
                       || part.startsWith(QLatin1String("vfo:"))) {
                const QString echo = part + QLatin1Char(';');
                QTimer::singleShot(150, this, [this, echo] { m_socket->sendTextMessage(echo); });
            }
        }
    }
    QString m_mode;
    QWebSocketServer m_server;
    QPointer<QWebSocket> m_socket;
    QTimer m_ask;
};

} // namespace

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    TestSettingsProfile settings(QStringLiteral("ft8-tci-over-test"));
    QCoreApplication app(argc, argv);
    const bool ft8 = argc > 1 && QByteArray(argv[1]) == "ft8";
    const QString startMode = argc > 2 ? QString::fromLatin1(argv[2]) : QStringLiteral("digu");
    const Ft8Mode mode = ft8 ? Ft8Mode::Ft8 : Ft8Mode::Ft4;
    const qint64 slotMs = ft8 ? 15000 : 7500;

    Server server(startMode);
    RadioModel radio;
    AudioEngine audio;
    // As MainWindow wires them.
    QObject::connect(&audio, &AudioEngine::txTransportPcmReady, &radio,
        [&](const QByteArray& pcm, TxAudioSource source, const TxCoordinator::Context& context, const TxStripFacts& strip) {
            radio.submitTxAudio(pcm, AudioEngine::DEFAULT_SAMPLE_RATE, source, context, strip);
        });
    QStringList refused;
    RadioInfo info;
    info.family = QStringLiteral("tci");
    info.address = QHostAddress(QHostAddress::LocalHost);
    info.port = server.port();
    info.model = info.name = QStringLiteral("TCI");
    info.serial = QStringLiteral("tci:test");
    radio.connectToRadio(info);
    check(QTest::qWaitFor([&] { return radio.isConnected() && radio.txSlice(); }, 5000), "connected, with a TX slice");
    if (failures) { return 1; }
    QObject::connect(radio.backend(), &IRadioBackend::transmitFailed, &app, [&](const QString& why) { refused << why; });
    const RadioCapabilities caps = radio.backendCapabilities();
    check(caps.canTransmit && caps.takesTxAudioOverSeam && caps.operatorTxSwitch.has_value(), "a TCI radio that transmits our audio");
    audio.applyBackendAudioCapabilities(true, caps, false, info.address);     // false: no microphone is opened

    Ft8TxController ctl(&radio, &audio);
    Ft8TxController::Settings s;
    s.mode = mode;
    s.myCall = QStringLiteral("K1ABC");
    s.txFreqHz = 1500;
    s.txFirst = ((nowMs() / slotMs + 1) % 2) == 0;                            // the next slot is ours
    ctl.setSettings(s);
    ctl.setSlice(radio.txSlice());
    ctl.setMessageProvider([] { return QStringLiteral("CQ K1ABC FN42"); });
    QStringList stops;
    bool finished = false, complete = false;
    QObject::connect(&ctl, &Ft8TxController::stopped, &app, [&](const QString& why, Ft8TxController::StopKind) { stops << why; });
    QObject::connect(&ctl, &Ft8TxController::overFinished, &app, [&](const QString&, bool ok) { finished = true; complete = ok; });
    check(ctl.enableTx(), "Enable Tx is accepted");
    std::printf("     block reason: '%s'\n", qPrintable(stops.join(QStringLiteral("; "))));
    QTest::qWaitFor([&] { return finished || !stops.isEmpty(); }, int(slotMs * 3));
    QTest::qWait(400);
    ctl.disableTx();
    QTest::qWait(100);

    check(finished && complete, "the over completed");
    check(refused.isEmpty(), "the backend refused nothing");
    std::printf("     stops: '%s'  refused: '%s'\n", qPrintable(stops.join(QStringLiteral("; "))), qPrintable(refused.join(QStringLiteral("; "))));
    check(server.keys == 1, "one key");
    check(server.unkeyAt > server.keyAt, "and an unkey");
    qsizetype first = -1, last = -1;
    for (std::size_t i = 0; i < server.played.size(); ++i) {
        if (std::abs(server.played[i]) > 1e-3f) { if (first < 0) { first = qsizetype(i); } last = qsizetype(i); }
    }
    const auto ms = [](qsizetype n) { return double(n) * 1000.0 / tci::kSampleRateHz; };
    const qint64 slotStart = (server.keyAt + slotMs / 2) / slotMs * slotMs;
    const double onAir = first < 0 ? 0 : ms(last - first);
    const double wanted = double(Ft8TxTiming::overMs(mode));
    const double start = double(server.airFrom - slotStart) + ms(first), end = double(server.airFrom) + ms(last);
    std::printf("     key at slot %+lld ms; signal starts at %+.0f ms (nominal %lld); %.0f of %.0f ms sent; "
                "unkey %.0f ms after its last sample\n", static_cast<long long>(server.keyAt - slotStart), start,
                static_cast<long long>(Ft8TxTiming::audioStartMs(mode)), onAir, wanted, double(server.unkeyAt) - end);
    check(first >= 0 && std::abs(onAir - wanted) < 40, "the whole message went out, nothing cut from either end");
    check(start - double(Ft8TxTiming::audioStartMs(mode)) < 400, "it starts less than 0.4 s late");
    check(double(server.unkeyAt) - end >= 250, "PTT is held well past the last sample (400 ms from the end of the audio)");
    int gaps = 0;
    for (qsizetype i = first + 240, run = 0; i < last - 240; ++i) {
        run = std::abs(server.played[std::size_t(i)]) < 1e-6f ? run + 1 : 0;
        if (run == 48) { ++gaps; }                                            // 2 ms of silence inside the message
    }
    check(gaps == 0, "no gap inside the message");
    const int modeAt = int(server.texts.indexOf(QStringLiteral("modulation:0,digu")));
    int keyIndex = -1;
    for (int i = 0; i < server.texts.size(); ++i) { if (server.texts[i].startsWith(QLatin1String("trx:0,true"))) { keyIndex = i; break; } }
    if (startMode == QLatin1String("usb")) { check(modeAt >= 0 && modeAt < keyIndex, "DIGU is asked for before the key"); }
    else { check(modeAt < 0, "already in DIGU: no setting is sent"); }
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
