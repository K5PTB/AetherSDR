#include "core/backends/xiegu/X6200Credentials.h"

#include "core/AppSettings.h"
#include "core/SettingsCredentialPolicy.h"
#include "core/backends/xiegu/OpenX6Protocol.h"

#include <QHash>
#include <QLoggingCategory>
#include <QPointer>
#include <QStandardPaths>
#include <QTimer>

#ifdef HAVE_KEYCHAIN
#include <qt6keychain/keychain.h>
#endif

namespace AetherSDR::xiegu {

namespace {

Q_LOGGING_CATEGORY(lcX6200Credentials, "aether.backend.x6200.credentials")

constexpr const char* kKeychainService = "AetherSDR";

QHash<QString, QString>& cache()
{
    static QHash<QString, QString> tokens;
    return tokens;
}

bool validId(const QString& id)
{
    if (id.size() != 64) { return false; }
    for (const QChar c : id) {
        if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9')) || (c >= QLatin1Char('a') && c <= QLatin1Char('f')))) {
            return false;
        }
    }
    return true;
}

}  // namespace

std::optional<QString> X6200Credentials::session(const QString& id)
{
    const auto it = cache().constFind(id);
    if (it == cache().constEnd()) { return std::nullopt; }
    return *it;
}

void X6200Credentials::setSession(const QString& id, const QString& token)
{
    if (validId(id) && validPanelToken(token)) { cache().insert(id, token); }
}

void X6200Credentials::clearSession(const QString& id) { cache().remove(id); }

bool X6200Credentials::persistentStoreAvailable()
{
#ifdef HAVE_KEYCHAIN
    return !QStandardPaths::isTestModeEnabled();
#else
    return false;
#endif
}

void X6200Credentials::load(const QString& id, QObject* context,
                            std::function<void(std::optional<QString>)> done)
{
    if (!context || !done) { return; }
    const QPointer<QObject> guard(context);
    if (!validId(id)) {
        QTimer::singleShot(0, context, [done] { done(std::nullopt); });
        return;
    }
    if (const auto cached = session(id)) {
        QTimer::singleShot(0, context, [done, token = *cached] { done(token); });
        return;
    }
    const QString key = SettingsCredentialPolicy::x6200CredentialKey(id);
#ifdef HAVE_KEYCHAIN
    if (persistentStoreAvailable()) {
        auto* job = new QKeychain::ReadPasswordJob(QLatin1String(kKeychainService));
        job->setAutoDelete(true);
        job->setKey(key);
        job->setInsecureFallback(false);
        QObject::connect(job, &QKeychain::Job::finished, context, [id, done](QKeychain::Job* finished) {
            QString token;
            if (finished->error() == QKeychain::NoError) {
                token = static_cast<QKeychain::ReadPasswordJob*>(finished)->textData();
            } else if (finished->error() != QKeychain::EntryNotFound) {
                qCWarning(lcX6200Credentials) << "X6200 token read failed:" << finished->errorString();
            }
            // A token saved while the read was out wins over what the keychain had.
            if (const auto cached = session(id)) {
                done(*cached);
            } else if (validPanelToken(token)) {
                setSession(id, token);
                done(token);
            } else {
                done(std::nullopt);
            }
        });
        job->start();
        return;
    }
#endif
    // No keychain: a token kept for this session by an earlier save, if any.
    const QString kept = AppSettings::instance().takeSessionCredential(key);
    if (validPanelToken(kept)) {
        setSession(id, kept);
        AppSettings::instance().setSessionCredential(key, kept);
    }
    QTimer::singleShot(0, context, [done, id] { done(session(id)); });
}

void X6200Credentials::save(const QString& id, const QString& token, QObject* context,
                            std::function<void(bool)> done)
{
    if (!validId(id) || !validPanelToken(token)) {
        if (context && done) { QTimer::singleShot(0, context, [done] { done(false); }); }
        return;
    }
    setSession(id, token);
    const QString key = SettingsCredentialPolicy::x6200CredentialKey(id);
#ifdef HAVE_KEYCHAIN
    if (persistentStoreAvailable()) {
        auto* job = new QKeychain::WritePasswordJob(QLatin1String(kKeychainService));
        job->setAutoDelete(true);
        job->setKey(key);
        job->setInsecureFallback(false);
        job->setTextData(token);
        const QPointer<QObject> guard(context);
        QObject::connect(job, &QKeychain::Job::finished, job, [guard, done](QKeychain::Job* finished) {
            const bool persisted = finished->error() == QKeychain::NoError;
            if (!persisted) {
                qCWarning(lcX6200Credentials) << "X6200 token write failed:" << finished->errorString();
            }
            if (guard && done) { done(persisted); }
        });
        job->start();
        return;
    }
#endif
    AppSettings::instance().setSessionCredential(key, token);
    if (context && done) { QTimer::singleShot(0, context, [done] { done(false); }); }
}

void X6200Credentials::forget(const QString& id)
{
    clearSession(id);
    if (!validId(id)) { return; }
    const QString key = SettingsCredentialPolicy::x6200CredentialKey(id);
#ifdef HAVE_KEYCHAIN
    if (persistentStoreAvailable()) {
        auto* job = new QKeychain::DeletePasswordJob(QLatin1String(kKeychainService));
        job->setAutoDelete(true);
        job->setKey(key);
        job->setInsecureFallback(false);
        job->start();
    }
#endif
    (void)AppSettings::instance().takeSessionCredential(key);
}

}  // namespace AetherSDR::xiegu
