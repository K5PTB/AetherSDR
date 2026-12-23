// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, logging: a logged QSO goes to Cloudlog or Wavelog and to eQSL.cc, each only when it is turned on
// (WSJT-X's Network/Cloudlog.cpp and Network/eqsl.cpp). Unlike WSJT-X:
//   - every failure is reported, never with the address of the request: eQSL's has the password in it;
//   - eQSL is asked over HTTPS, and an upload does not cancel the one before it;
//   - the request bodies are encoded, so a quote in a comment or a '+' in a password arrives as it is.

#include "models/Ft8Log.h"
#include "models/Ft8ToolConfig.h"

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QNetworkRequest;

namespace AetherSDR {

class Ft8LogSecrets;

class Ft8LogUploads : public QObject {
    Q_OBJECT
public:
    static constexpr const char* kEqslUrl = "https://www.eqsl.cc/qslcard/importADIF.cfm";
    static constexpr int kTimeoutMs = 30000;

    explicit Ft8LogUploads(QObject* parent = nullptr);

    void setConfig(const Ft8ToolConfig::Logging& logging) { m_cfg = logging; }
    void setSecrets(Ft8LogSecrets* secrets) { m_secrets = secrets; }

    // Sends one logged QSO wherever the settings say. The secrets are read first if they have not been.
    void upload(const Ft8LogQso& qso, const QByteArray& adif);

    // The Test API Key button. The answer has `ok` only for a key that may add QSOs.
    void testCloudlog(const QString& url, const QString& key, QObject* context,
                      std::function<void(bool ok, const QString& text)> answer);

    // The address without a trailing slash or the API path some paste with it (Cloudlog.cpp:101-110).
    static QString cloudlogBase(const QString& url);
    // An http or https address with a host.
    static bool validAddress(const QString& url);
    // eQSL's record (eqsl.cpp:39-56).
    static QString eqslAdif(const QString& user, const QString& password, const QString& nickname, const Ft8LogQso& q);

    // For the tests: another eQSL, and a shorter wait.
    void setEqslUrl(const QUrl& url) { m_eqslUrl = url; }
    void setTimeoutMs(int ms) { m_timeoutMs = ms; }

signals:
    void failed(const QString& text);
    void uploaded(const QString& service);

private:
    void uploadToCloudlog(const Ft8LogQso& q, const QByteArray& adif);
    void uploadToEqsl(const Ft8LogQso& q);
    QNetworkRequest request(const QUrl& url) const;
    // Why the request failed, in our own words; empty when it did not.
    QString problem(QNetworkReply* reply) const;
    void fail(const QString& service, const QString& call, const QString& why);

    QNetworkAccessManager* m_net{nullptr};
    Ft8LogSecrets* m_secrets{nullptr};
    Ft8ToolConfig::Logging m_cfg;
    QUrl m_eqslUrl;
    int m_timeoutMs{kTimeoutMs};
};

} // namespace AetherSDR
