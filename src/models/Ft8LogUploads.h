// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), logging: the Cloudlog / Wavelog and eQSL.cc uploads of WSJT-X
// 3.0.2 (Network/Cloudlog.cpp, Network/eqsl.cpp). Each upload happens only when the caller asks for it,
// which the logger does only for an enabled group. Tests point them at a QTcpServer on 127.0.0.1.

#include <QByteArray>
#include <QDateTime>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;

namespace AetherSDR {

class Ft8Cloudlog : public QObject {
    Q_OBJECT
public:
    explicit Ft8Cloudlog(QObject* parent = nullptr);

    // POST {url}/index.php/api/qso with {"key", "station_profile_id", "type":"adif", "string": ADIF + "<eor>"}.
    void logQso(const QString& apiUrl, const QString& apiKey, int stationId, const QByteArray& adif);
    // GET {url}/index.php/api/auth/{key}: the Test API Key button. The reply is read as XML-ish text:
    // "<status>Valid</status>" with "<rights>rw</rights>" is OK, Valid without it read-only, else invalid.
    void testApi(const QString& apiUrl, const QString& apiKey);

    // The exact request path of an upload or a test (public for the test).
    static QString apiBase(const QString& url);

signals:
    void apiKeyOk();
    void apiKeyReadOnly();
    void apiKeyInvalid();
    // An upload did not reach the log: the server said "failed" (with its reason) or the network failed.
    void uploadFailed(const QString& reason);
    void uploadDone();

private:
    QNetworkAccessManager* m_nam;
};

class Ft8Eqsl : public QObject {
    Q_OBJECT
public:
    static constexpr const char* kEndpoint = "http://www.eqsl.cc/qslcard/importADIF.cfm";   // eqsl.cpp:21

    explicit Ft8Eqsl(QObject* parent = nullptr);

    // Where uploads go. Production leaves it alone; the tests set a localhost URL.
    void setEndpoint(const QUrl& url) { m_endpoint = url; }
    QUrl endpoint() const { return m_endpoint; }

    void upload(const QString& user, const QString& password, const QString& nickname, const QString& call,
                const QString& mode, const QDateTime& on, const QString& rptSent, const QString& band,
                const QString& comments);

    // The ADIF of the request (eqsl.cpp:39-56), public for the test.
    static QString adifFor(const QString& user, const QString& password, const QString& nickname,
                           const QString& call, const QString& mode, const QDateTime& on,
                           const QString& rptSent, const QString& band, const QString& comments);

signals:
    void uploadFailed(const QString& reason);
    void uploadDone();

private:
    QNetworkAccessManager* m_nam;
    QUrl m_endpoint;
    QPointer<QNetworkReply> m_reply;
};

} // namespace AetherSDR
