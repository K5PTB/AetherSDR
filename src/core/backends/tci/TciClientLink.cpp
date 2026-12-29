#include "core/backends/tci/TciClientLink.h"

#include <QLoggingCategory>
#include <QPointer>
#include <QWebSocket>

namespace AetherSDR::tci {

Q_LOGGING_CATEGORY(lcTciLink, "aether.backend.tci.link")

namespace {
// A TCI frame is a 64-byte header and at most 16384 float samples; text is short.
constexpr qint64 kMaxIncomingMessageBytes = 256 * 1024;
}

TciClientLink::TciClientLink(QObject* parent)
    : QObject(parent)
{
    m_ping.setInterval(kPingMs);
    connect(&m_ping, &QTimer::timeout, this, &TciClientLink::onPingTimer);
}

TciClientLink::~TciClientLink()
{
    m_closing = true;
    if (m_socket) {
        m_socket->disconnect(this);
        m_socket->abort();
    }
}

void TciClientLink::open(const QUrl& url)
{
    if (m_socket) { return; }
    m_socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    m_socket->setMaxAllowedIncomingMessageSize(kMaxIncomingMessageBytes);
    connect(m_socket, &QWebSocket::connected, this, [this] {
        m_heard.start();
        m_ping.start();
        emit opened();
    });
    connect(m_socket, &QWebSocket::textMessageReceived, this, &TciClientLink::onText);
    connect(m_socket, &QWebSocket::binaryMessageReceived, this, &TciClientLink::onBinary);
    connect(m_socket, &QWebSocket::pong, this, [this](quint64 elapsedMs, const QByteArray&) {
        if (m_closing) { return; }
        m_heard.start();
        emit roundTrip(static_cast<int>(elapsedMs));
    });
    connect(m_socket, &QWebSocket::disconnected, this, [this] {
        lose(tr("The TCI server closed the connection."));
    });
    connect(m_socket, &QWebSocket::errorOccurred, this, [this] {
        lose(tr("TCI connection error: %1").arg(m_socket->errorString()));
    });
    qCDebug(lcTciLink) << "opening" << url.toString();
    m_socket->open(url);
}

void TciClientLink::close()
{
    if (m_socket && !m_closing && m_socket->isValid()) {
        if (m_tuning) {
            send(tuneCommand(*m_tuning, false));
            send(unkeyCommand(*m_tuning));
        }
        if (m_keyed) { send(unkeyCommand(*m_keyed)); }
        if (m_audioReceiver) { send(audioStopCommand(*m_audioReceiver)); }
        m_socket->flush();
    }
    m_closing = true;
    m_tuning.reset();
    m_keyed.reset();
    m_ping.stop();
    if (m_socket) { m_socket->close(); }
}

bool TciClientLink::send(const QString& text)
{
    if (!isAllowedText(text)) {
        qCWarning(lcTciLink) << "refusing to send a text that is not on the whitelist:" << text.left(80);
        return false;
    }
    if (m_closing || !m_socket || !m_socket->isValid()) { return false; }
    qCDebug(lcTciLink) << "send" << text;
    m_socket->sendTextMessage(text);
    return true;
}

bool TciClientLink::startAudio(int receiver)
{
    // The format first, so the first frame is already ours.
    for (const QString& text : audioFormatCommands()) {
        if (!send(text)) { return false; }
    }
    if (!send(audioStartCommand(receiver))) { return false; }
    m_audioReceiver = receiver;
    return true;
}

bool TciClientLink::requestKey(int receiver, bool withAudio)
{
    if (!send(keyCommand(receiver, withAudio))) { return false; }
    m_keyed = receiver;
    m_keyedWithAudio = withAudio;
    return true;
}

bool TciClientLink::requestUnkey(int receiver)
{
    const bool sent = send(unkeyCommand(receiver));
    m_keyed.reset();
    return sent;
}

bool TciClientLink::requestTune(int receiver, bool on)
{
    // Outstanding before it is sent, and until a stop has gone out: close() then stops it.
    if (on) { m_tuning = receiver; }
    const bool sent = send(tuneCommand(receiver, on));
    if (sent != on) { m_tuning.reset(); }
    return sent;
}

bool TciClientLink::sendTxAudio(int receiver, const std::vector<float>& mono, int channels)
{
    if (m_keyed != receiver || !m_keyedWithAudio || m_closing || !m_socket || !m_socket->isValid()) { return false; }
    const auto frame = encodeTxAudio(receiver, mono, channels);
    if (!frame) { return false; }
    m_socket->sendBinaryMessage(*frame);
    return true;
}

void TciClientLink::pingNow()
{
    if (!m_closing && m_socket && m_socket->isValid()) { m_socket->ping(); }
}

void TciClientLink::onPingTimer()
{
    if (m_heard.isValid() && m_heard.elapsed() > kSilentMs) {
        lose(tr("The TCI server stopped answering."));
        return;
    }
    pingNow();
}

void TciClientLink::onText(const QString& text)
{
    if (m_closing) { return; }
    m_heard.start();
    // A command can end the session (and this object's use) from within its handler.
    const QPointer<TciClientLink> alive(this);
    for (const Command& c : parseCommands(text)) {
        emit commandReceived(c);
        if (!alive || m_closing) { return; }
    }
}

void TciClientLink::onBinary(const QByteArray& frame)
{
    if (m_closing) { return; }
    m_heard.start();
    if (const auto request = parseTxChrono(frame)) {
        emit txRequested(*request);
        return;
    }
    const auto audio = parseAudio(frame);
    if (audio && audio->type != kTypeRxAudio) { return; }
    // Played at the wrong rate it is an octave off, and there is no resampler here.
    if (!audio || audio->sampleRate != kSampleRateHz) {
        if (!m_formatWarned) {
            m_formatWarned = true;
            qCWarning(lcTciLink) << "audio in a format that was not asked for is dropped:" << frame.size()
                                 << "bytes," << (audio ? audio->sampleRate : 0) << "Hz";
        }
        return;
    }
    if (!audio->mono.empty()) { emit rxAudio(audio->receiver, audio->mono); }
}

void TciClientLink::lose(const QString& reason)
{
    if (m_closing || m_lost) { return; }
    m_lost = true;
    m_ping.stop();
    emit linkLost(reason);
}

}  // namespace AetherSDR::tci
