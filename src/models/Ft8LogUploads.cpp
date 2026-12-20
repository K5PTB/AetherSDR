// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8LogUploads.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QCoreApplication>
#include <QRegularExpression>

namespace AetherSDR {

namespace {

QByteArray userAgent()
{
    return QByteArray("AetherSDR FT8 ") + QCoreApplication::applicationVersion().toUtf8();
}

} // namespace

Ft8Cloudlog::Ft8Cloudlog(QObject* parent) : QObject(parent), m_nam(new QNetworkAccessManager(this)) {}

// Cloudlog.cpp:101-110 (testApi): a trailing slash and a full API path are removed.
QString Ft8Cloudlog::apiBase(const QString& url)
{
    QString u = url.trimmed();
    if (u.endsWith(QLatin1Char('/'))) u.chop(1);
    const QString tail = QStringLiteral("/index.php/api/qso");
    if (u.endsWith(tail)) u.chop(tail.size());
    return u;
}

// Cloudlog.cpp:50-72. The body is built with QJsonObject, not by pasting strings together as WSJT-X does,
// so a quote or a backslash in a comment cannot break the JSON.
void Ft8Cloudlog::logQso(const QString& apiUrl, const QString& apiKey, int stationId, const QByteArray& adif)
{
    QJsonObject body;
    body.insert(QStringLiteral("key"), apiKey);
    body.insert(QStringLiteral("station_profile_id"), QString::number(stationId));
    body.insert(QStringLiteral("type"), QStringLiteral("adif"));
    body.insert(QStringLiteral("string"), QString::fromLatin1(adif) + QStringLiteral("<eor>"));
    QNetworkRequest request(QUrl(apiUrl + QStringLiteral("/index.php/api/qso")));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("User-Agent", userAgent());
    QNetworkReply* reply = m_nam->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        const QByteArray data = reply->readAll();
        const QJsonObject obj = QJsonDocument::fromJson(data).object();
        if (obj.value(QStringLiteral("status")).toString() == QLatin1String("failed")) {   // Cloudlog.cpp:140
            emit uploadFailed(tr("Cloudlog could not take the QSO: %1").arg(obj.value(QStringLiteral("reason")).toString()));
        } else if (reply->error() != QNetworkReply::NoError) {
            // WSJT-X says nothing here; a QSO that never arrived is worth a line.
            emit uploadFailed(tr("Cloudlog upload failed: %1").arg(reply->errorString()));
        } else {
            emit uploadDone();
        }
    });
}

// Cloudlog.cpp:74-123.
void Ft8Cloudlog::testApi(const QString& apiUrl, const QString& apiKey)
{
    QNetworkRequest request(QUrl(apiBase(apiUrl) + QStringLiteral("/index.php/api/auth/") + apiKey));
    request.setRawHeader("User-Agent", userAgent());
    QNetworkReply* reply = m_nam->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        const QString result = QString::fromUtf8(reply->readAll());
        if (result.contains(QLatin1String("<status>Valid</status>"))) {
            if (result.contains(QLatin1String("<rights>rw</rights>"))) emit apiKeyOk();
            else emit apiKeyReadOnly();
        } else {
            emit apiKeyInvalid();
        }
    });
}

Ft8Eqsl::Ft8Eqsl(QObject* parent)
    : QObject(parent), m_nam(new QNetworkAccessManager(this)), m_endpoint(QString::fromLatin1(kEndpoint)) {}

namespace {
QString tag(const char* name, const QString& v)
{
    return QStringLiteral("<%1:%2>%3").arg(QLatin1String(name)).arg(v.length()).arg(v);
}
} // namespace

// eqsl.cpp:39-56. The program id says AetherSDR (WSJT-X's file says JTDX).
QString Ft8Eqsl::adifFor(const QString& user, const QString& password, const QString& nickname,
                         const QString& call, const QString& mode, const QDateTime& on, const QString& rptSent,
                         const QString& band, const QString& comments)
{
    QString a = QStringLiteral("<ADIF_VER:5>2.1.9");
    a += tag("EQSL_USER", user);
    a += tag("EQSL_PSWD", password);
    a += QStringLiteral("<PROGRAMID:9>AetherSDR<EOH>") + tag("APP_EQSL_QTH_NICKNAME", nickname);
    a += tag("CALL", call);
    a += tag("MODE", mode);
    a += QStringLiteral("<QSO_DATE:8>") + on.date().toString(QStringLiteral("yyyyMMdd"));
    a += QStringLiteral("<TIME_ON:4>") + on.time().toString(QStringLiteral("hhmm"));
    a += tag("RST_SENT", rptSent);
    a += tag("BAND", band);
    if (!comments.isEmpty()) a += tag("QSLMSG", comments);
    a += QStringLiteral("<EOR>");
    return a;
}

// eqsl.cpp:25-37 and 78-95: a GET with the ADIF in the ADIFdata query item, the previous one aborted.
// The value is percent-encoded whole, so an '&' or '+' in the password cannot split it.
void Ft8Eqsl::upload(const QString& user, const QString& password, const QString& nickname, const QString& call,
                     const QString& mode, const QDateTime& on, const QString& rptSent, const QString& band,
                     const QString& comments)
{
    if (m_reply && m_reply->isRunning()) m_reply->abort();
    const QString adif = adifFor(user, password, nickname, call, mode, on, rptSent, band, comments);
    QUrl url = m_endpoint;
    url.setQuery(QStringLiteral("ADIFdata=") + QString::fromLatin1(QUrl::toPercentEncoding(adif)),
                 QUrl::StrictMode);
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", userAgent());
    QNetworkReply* reply = m_nam->get(request);
    m_reply = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply->error() == QNetworkReply::OperationCanceledError) return;
        if (reply->error() != QNetworkReply::NoError) {
            emit uploadFailed(tr("eQSL upload failed: %1").arg(reply->errorString()));
            return;
        }
        // eQSL answers 200 with a page; a refusal is a line "Error: ..." (WSJT-X never reads it).
        const QString body = QString::fromUtf8(reply->readAll());
        const QRegularExpressionMatch m = QRegularExpression(QStringLiteral("Error:[^\\r\\n<]*")).match(body);
        if (m.hasMatch()) emit uploadFailed(tr("eQSL refused the QSO: %1").arg(m.captured().trimmed()));
        else emit uploadDone();
    });
}

} // namespace AetherSDR
