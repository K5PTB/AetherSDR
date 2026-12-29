#pragma once

#include <QByteArray>
#include <QHostAddress>
#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>
#include <memory>

class QWebSocket;

namespace AetherSDR::tci {

// What carries TCI's text and binary messages, and nothing else: no TCI in here. A test
// injects its own and feeds a server's messages in without a socket
// (docs/agents/tests-ci.md, "Test-layer boundary").
class TciTransport : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;

    virtual void open(const QUrl& url) = 0;
    [[nodiscard]] virtual bool isOpen() const = 0;
    [[nodiscard]] virtual QHostAddress peerAddress() const = 0;
    virtual void sendText(const QString& text) = 0;
    virtual void sendBinary(const QByteArray& frame) = 0;
    virtual void ping() = 0;
    // What was sent goes out first.
    virtual void close() = 0;
    virtual void abort() = 0;

signals:
    void opened();
    void textReceived(const QString& text);
    void binaryReceived(const QByteArray& frame);
    void pong(int elapsedMs);
    // Closed by the server, or failed: `error` is empty or says how.
    void lost(const QString& error);
};

using TciTransportFactory = std::function<std::unique_ptr<TciTransport>()>;

// The real one.
class TciWebSocketTransport : public TciTransport {
    Q_OBJECT

public:
    explicit TciWebSocketTransport(QObject* parent = nullptr);
    ~TciWebSocketTransport() override;

    void open(const QUrl& url) override;
    [[nodiscard]] bool isOpen() const override;
    [[nodiscard]] QHostAddress peerAddress() const override;
    void sendText(const QString& text) override;
    void sendBinary(const QByteArray& frame) override;
    void ping() override;
    void close() override;
    void abort() override;

private:
    QWebSocket* m_socket = nullptr;
};

}  // namespace AetherSDR::tci
