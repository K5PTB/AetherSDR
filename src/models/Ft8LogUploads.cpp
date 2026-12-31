// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8LogUploads.h"

#include "models/Ft8LogSecrets.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>

namespace AetherSDR {

namespace {

constexpr qint64 kMaxAnswer = 64 * 1024;

QString tag(const char* name, const QString& v)
{
    return QStringLiteral("<%1:%2>%3").arg(QLatin1String(name)).arg(v.size()).arg(v);
}

} // namespace

Ft8LogUploads::Ft8LogUploads(QObject* parent)
    : QObject(parent), m_net(new QNetworkAccessManager(this)), m_eqslUrl(QString::fromLatin1(kEqslUrl)) {}

QString Ft8LogUploads::cloudlogBase(const QString& url)
{
    QString u = url.trimmed();
    while (u.endsWith(QLatin1Char('/'))) u.chop(1);
    const QString tail = QStringLiteral("/index.php/api/qso");
    if (u.endsWith(tail)) u.chop(tail.size());
    return u;
}

bool Ft8LogUploads::validAddress(const QString& url)
{
    const QUrl u(cloudlogBase(url), QUrl::StrictMode);
    return u.isValid() && !u.host().isEmpty() && (u.scheme() == QLatin1String("https") || u.scheme() == QLatin1String("http"));
}

QNetworkRequest Ft8LogUploads::request(const QUrl& url) const
{
    QNetworkRequest r(url);
    r.setRawHeader("User-Agent", "AetherSDR FT8 " + QCoreApplication::applicationVersion().toUtf8());
    r.setTransferTimeout(m_timeoutMs);
    return r;
}

// QNetworkReply::errorString() quotes the whole address, so it is never used.
QString Ft8LogUploads::problem(QNetworkReply* reply) const
{
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    switch (reply->error()) {
    case QNetworkReply::NoError:
        return {};
    case QNetworkReply::HostNotFoundError:
        return tr("the server was not found");
    case QNetworkReply::ConnectionRefusedError:
        return tr("the server refused the connection");
    case QNetworkReply::TimeoutError:
    case QNetworkReply::OperationCanceledError:
        return tr("no answer within %1 s").arg(m_timeoutMs / 1000);
    case QNetworkReply::SslHandshakeFailedError:
        return tr("no secure connection");
    default:
        return status > 0 ? tr("the server answered with error %1").arg(status)
                          : tr("network error %1").arg(int(reply->error()));
    }
}

void Ft8LogUploads::fail(const QString& service, const QString& call, const QString& why)
{
    emit failed(tr("%1 is in your log, but not on %2: %3").arg(call, service, why));
}

void Ft8LogUploads::upload(const Ft8LogQso& q, const QByteArray& adif)
{
    if ((!m_cfg.cloudlog && !m_cfg.eqsl) || !m_secrets) return;
    m_secrets->whenLoaded(this, [this, q, adif] {
        if (m_cfg.cloudlog) uploadToCloudlog(q, adif);
        if (m_cfg.eqsl) uploadToEqsl(q);
    });
}

// POST {address}/index.php/api/qso (Cloudlog.cpp:50-72, 140).
void Ft8LogUploads::uploadToCloudlog(const Ft8LogQso& q, const QByteArray& adif)
{
    const QString service = QStringLiteral("Cloudlog");
    if (!validAddress(m_cfg.cloudlogUrl) || m_secrets->cloudlogApiKey().isEmpty()) {
        fail(service, q.call, tr("the address or the API key is missing (Settings, Logging)"));
        return;
    }
    const QJsonObject body{
        {QStringLiteral("key"), m_secrets->cloudlogApiKey()},
        {QStringLiteral("station_profile_id"), QString::number(m_cfg.cloudlogStationId)},
        {QStringLiteral("type"), QStringLiteral("adif")},
        {QStringLiteral("string"), QString::fromLatin1(adif) + QStringLiteral("<eor>")},
    };
    QNetworkRequest r = request(QUrl(cloudlogBase(m_cfg.cloudlogUrl) + QStringLiteral("/index.php/api/qso")));
    r.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    QNetworkReply* reply = m_net->post(r, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, service, call = q.call] {
        reply->deleteLater();
        const QJsonObject answer = QJsonDocument::fromJson(reply->read(kMaxAnswer)).object();
        const QString why = problem(reply);
        if (answer.value(QStringLiteral("status")).toString() == QLatin1String("failed")) {
            fail(service, call, answer.value(QStringLiteral("reason")).toString());
        } else if (!why.isEmpty()) {
            fail(service, call, why);
        } else {
            emit uploaded(service);
        }
    });
}

// GET {address}/index.php/api/auth/{key} (Cloudlog.cpp:74-123).
void Ft8LogUploads::testCloudlog(const QString& url, const QString& key, QObject* context,
                                 std::function<void(bool, const QString&)> answer)
{
    if (!validAddress(url)) {
        answer(false, tr("Enter the address, starting with https://"));
        return;
    }
    const QString path = QStringLiteral("/index.php/api/auth/") + QString::fromLatin1(QUrl::toPercentEncoding(key.trimmed()));
    QNetworkReply* reply = m_net->get(request(QUrl(cloudlogBase(url) + path)));
    connect(reply, &QNetworkReply::finished, context, [this, reply, answer = std::move(answer)] {
        const QByteArray body = reply->read(kMaxAnswer);
        if (body.contains("<status>Valid</status>")) {
            const bool ok = body.contains("<rights>rw</rights>");
            answer(ok, ok ? tr("API key OK") : tr("API key read-only"));
        } else if (body.contains("<status>")) {
            answer(false, tr("API key invalid"));
        } else {
            const QString why = problem(reply);
            answer(false, why.isEmpty() ? tr("No Cloudlog or Wavelog there") : tr("Not tested: %1").arg(why));
        }
    });
    connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
}

QString Ft8LogUploads::eqslAdif(const QString& user, const QString& password, const QString& nickname, const Ft8LogQso& q)
{
    const QDateTime on = q.on.toUTC();
    QString a = QStringLiteral("<ADIF_VER:5>2.1.9") + tag("EQSL_USER", user) + tag("EQSL_PSWD", password)
                + QStringLiteral("<PROGRAMID:9>AetherSDR<EOH>") + tag("APP_EQSL_QTH_NICKNAME", nickname)
                + tag("CALL", q.call) + tag("MODE", q.mode) + tag("QSO_DATE", on.toString(QStringLiteral("yyyyMMdd")))
                + tag("TIME_ON", on.toString(QStringLiteral("HHmm"))) + tag("RST_SENT", q.rptSent) + tag("BAND", q.band);
    if (!q.comments.isEmpty()) a += tag("QSLMSG", q.comments);
    return a + QStringLiteral("<EOR>");
}

// GET with the record in ADIFdata (eqsl.cpp:25-37), which is how eQSL takes it.
void Ft8LogUploads::uploadToEqsl(const Ft8LogQso& q)
{
    const QString service = QStringLiteral("eQSL.cc");
    if (m_cfg.eqslUser.isEmpty() || m_secrets->eqslPassword().isEmpty()) {
        fail(service, q.call, tr("the username or the password is missing (Settings, Logging)"));
        return;
    }
    QUrl url = m_eqslUrl;
    url.setQuery(QStringLiteral("ADIFdata=") + QString::fromLatin1(QUrl::toPercentEncoding(
                     eqslAdif(m_cfg.eqslUser, m_secrets->eqslPassword(), m_cfg.eqslNick, q))), QUrl::StrictMode);
    QNetworkReply* reply = m_net->get(request(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, service, call = q.call] {
        reply->deleteLater();
        const QString why = problem(reply);
        if (!why.isEmpty()) {
            fail(service, call, why);
            return;
        }
        // eQSL answers 200 with a page; a refusal is a line "Error: ...".
        static const QRegularExpression refusal(QStringLiteral("Error:[^\\r\\n<]*"));
        const QRegularExpressionMatch m = refusal.match(QString::fromUtf8(reply->read(kMaxAnswer)));
        if (m.hasMatch()) {
            fail(service, call, m.captured().trimmed());
        } else {
            emit uploaded(service);
        }
    });
}

} // namespace AetherSDR
