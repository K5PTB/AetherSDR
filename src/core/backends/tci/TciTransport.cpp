#include "core/backends/tci/TciTransport.h"

#include <QWebSocket>

namespace AetherSDR::tci {

namespace {
// A TCI frame is a 64-byte header and at most 16384 float samples; text is short.
constexpr qint64 kMaxIncomingMessageBytes = 256 * 1024;
}

TciWebSocketTransport::TciWebSocketTransport(QObject* parent)
    : TciTransport(parent),
      m_socket(new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this))
{
    m_socket->setMaxAllowedIncomingMessageSize(kMaxIncomingMessageBytes);
    connect(m_socket, &QWebSocket::connected, this, &TciTransport::opened);
    connect(m_socket, &QWebSocket::textMessageReceived, this, &TciTransport::textReceived);
    connect(m_socket, &QWebSocket::binaryMessageReceived, this, &TciTransport::binaryReceived);
    connect(m_socket, &QWebSocket::pong, this,
            [this](quint64 elapsedMs, const QByteArray&) { emit pong(static_cast<int>(elapsedMs)); });
    connect(m_socket, &QWebSocket::disconnected, this, [this] { emit lost(QString()); });
    connect(m_socket, &QWebSocket::errorOccurred, this, [this] { emit lost(m_socket->errorString()); });
}

TciWebSocketTransport::~TciWebSocketTransport()
{
    m_socket->disconnect(this);
    m_socket->abort();
}

void TciWebSocketTransport::open(const QUrl& url) { m_socket->open(url); }
bool TciWebSocketTransport::isOpen() const { return m_socket->isValid(); }
QHostAddress TciWebSocketTransport::peerAddress() const { return m_socket->peerAddress(); }
void TciWebSocketTransport::sendText(const QString& text) { m_socket->sendTextMessage(text); }
void TciWebSocketTransport::sendBinary(const QByteArray& frame) { m_socket->sendBinaryMessage(frame); }
void TciWebSocketTransport::ping() { m_socket->ping(); }
void TciWebSocketTransport::abort() { m_socket->abort(); }

void TciWebSocketTransport::close()
{
    m_socket->flush();
    m_socket->close();
}

}  // namespace AetherSDR::tci
