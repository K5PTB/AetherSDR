#pragma once
// Test doubles for the FT8 upload tests: an HTTP server on 127.0.0.1 that records
// every request, and an in-memory credential store standing in for the keychain. Nothing here ever reaches
// a real host or the real keychain.

#include "core/KiwiSdrCredentialStore.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>

#include <functional>
#include <memory>

namespace Ft8Fake {

struct Request {
    QByteArray method;
    QByteArray target;                 // path and query, as sent
    QHash<QByteArray, QByteArray> headers;   // lower-case names
    QByteArray body;
};

class HttpServer : public QObject {
public:
    HttpServer()
    {
        m_server.listen(QHostAddress::LocalHost, 0);
        QObject::connect(&m_server, &QTcpServer::newConnection, [this] {
            while (QTcpSocket* s = m_server.nextPendingConnection()) {
                s->setParent(this);
                QObject::connect(s, &QTcpSocket::readyRead, [this, s] { onData(s); });
            }
        });
    }
    quint16 port() const { return m_server.serverPort(); }
    QString url() const { return QStringLiteral("http://127.0.0.1:%1").arg(port()); }
    QList<Request> requests;
    QByteArray response = "{\"status\":\"created\"}";
    QByteArray contentType = "application/json";
    int status = 200;
    bool silent = false;   // takes the request and never answers

private:
    void onData(QTcpSocket* s)
    {
        QByteArray& buf = m_buffers[s];
        buf += s->readAll();
        const int end = buf.indexOf("\r\n\r\n");
        if (end < 0) return;
        const QList<QByteArray> lines = buf.left(end).split('\n');
        Request r;
        const QList<QByteArray> first = lines.first().trimmed().split(' ');
        r.method = first.value(0);
        r.target = first.value(1);
        for (int i = 1; i < lines.size(); ++i) {
            const int colon = lines[i].indexOf(':');
            if (colon > 0) r.headers.insert(lines[i].left(colon).trimmed().toLower(), lines[i].mid(colon + 1).trimmed());
        }
        const int length = r.headers.value("content-length").toInt();
        if (buf.size() - (end + 4) < length) return;
        r.body = buf.mid(end + 4, length);
        buf.clear();
        requests.append(r);
        if (silent) return;
        s->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: " + contentType
                 + "\r\nContent-Length: " + QByteArray::number(response.size()) + "\r\nConnection: close\r\n\r\n"
                 + response);
        s->disconnectFromHost();
    }
    QTcpServer m_server;
    QHash<QTcpSocket*, QByteArray> m_buffers;
};

// IKiwiSdrCredentialStore in memory, calling back on the next event-loop turn as the real one does.
class MemoryStore : public AetherSDR::IKiwiSdrCredentialStore {
public:
    QHash<QString, QString> values;
    QList<QString> operations;   // "write key", "remove key", "read key"
    bool isPersistent() const override { return true; }
    void read(const QString& key, QObject* context, Callback cb) override
    {
        operations.append(QStringLiteral("read ") + key);
        AetherSDR::KiwiSdrCredentialResult r;
        if (values.contains(key)) r.value = values.value(key);
        else r.code = AetherSDR::KiwiSdrCredentialResultCode::NotFound;
        QTimer::singleShot(0, context, [cb, r] { cb(r); });
    }
    void write(const QString& key, const QString& value, QObject* context, Callback cb) override
    {
        operations.append(QStringLiteral("write ") + key);
        values.insert(key, value);
        QTimer::singleShot(0, context, [cb] { cb({}); });
    }
    void remove(const QString& key, QObject* context, Callback cb) override
    {
        operations.append(QStringLiteral("remove ") + key);
        values.remove(key);
        QTimer::singleShot(0, context, [cb] { cb({}); });
    }
};

inline bool waitFor(const std::function<bool()>& done, int ms = 3000)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
    return done();
}

// Pump events to show that something does NOT happen.
inline void settle(int ms = 250)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
}

} // namespace Ft8Fake
