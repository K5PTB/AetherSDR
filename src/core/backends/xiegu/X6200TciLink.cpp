#include "core/backends/xiegu/X6200TciLink.h"

#include "core/backends/xiegu/OpenX6Protocol.h"

#include <QLoggingCategory>
#include <QWebSocket>

namespace AetherSDR::xiegu {

Q_LOGGING_CATEGORY(lcX6200Tci, "aether.backend.x6200.tci")

namespace {
// A TCI frame is a 64-byte header and at most 16384 float samples; text is short.
constexpr qint64 kMaxIncomingMessageBytes = 256 * 1024;
}

X6200TciLink::X6200TciLink(QObject* parent)
    : QObject(parent)
{
}

X6200TciLink::~X6200TciLink()
{
    m_closing = true;
    if (m_socket) {
        m_socket->disconnect(this);
        m_socket->abort();
    }
}

bool X6200TciLink::isAllowedText(const QString& text)
{
    return text == tciAudioSampleRateCommand() || text == tciAudioSampleTypeCommand()
        || text == tciAudioChannelsCommand() || text == tciAudioStartCommand()
        || text == tciAudioStopCommand();
}

void X6200TciLink::open(const QUrl& url)
{
    if (m_socket) { return; }
    m_closing = false;
    m_lost = false;
    m_socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    m_socket->setMaxAllowedIncomingMessageSize(kMaxIncomingMessageBytes);
    connect(m_socket, &QWebSocket::connected, this, [this] {
        // The format first, then the start, so the first frame is already ours.
        send(tciAudioSampleRateCommand());
        send(tciAudioSampleTypeCommand());
        send(tciAudioChannelsCommand());
        send(tciAudioStartCommand());
    });
    connect(m_socket, &QWebSocket::textMessageReceived, this, [this](const QString& text) {
        if (!m_closing) { qCDebug(lcX6200Tci) << "text ignored in M1:" << text.left(120); }
    });
    connect(m_socket, &QWebSocket::binaryMessageReceived, this, &X6200TciLink::onBinary);
    connect(m_socket, &QWebSocket::disconnected, this, [this] {
        lose(tr("The X6200 TCI connection closed."));
    });
    connect(m_socket, &QWebSocket::errorOccurred, this, [this] {
        lose(tr("X6200 TCI connection error: %1").arg(m_socket->errorString()));
    });
    qCDebug(lcX6200Tci) << "opening" << url.toString();
    m_socket->open(url);
}

void X6200TciLink::close()
{
    if (m_socket && !m_closing && m_socket->isValid()) {
        send(tciAudioStopCommand());
        m_socket->flush();
    }
    m_closing = true;
    if (m_socket) { m_socket->close(); }
}

void X6200TciLink::send(const QString& text)
{
    if (!isAllowedText(text)) {
        qWarning() << "X6200TciLink: refusing to send" << text << "(RX audio only in M1)";
        return;
    }
    if (m_socket && m_socket->isValid()) { m_socket->sendTextMessage(text); }
}

void X6200TciLink::lose(const QString& reason)
{
    if (m_closing || m_lost) { return; }
    m_lost = true;
    emit linkLost(reason);
}

void X6200TciLink::onBinary(const QByteArray& frame)
{
    if (m_closing) { return; }
    const auto audio = parseTciAudio(frame);
    if (!audio || audio->header.type != kTciTypeRxAudio) { return; }
    // Played at the wrong rate it is an octave off; there is no resampler.
    if (audio->header.sampleRate != kSampleRateHz || audio->samples.empty()) { return; }
    emit rxAudio(audio->samples);
}

}  // namespace AetherSDR::xiegu
