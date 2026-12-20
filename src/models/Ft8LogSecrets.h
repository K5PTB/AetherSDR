// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), logging: the two secrets of the upload groups, the Cloudlog /
// Wavelog API key and the eQSL password. They live in the system keychain (service "AetherSDR", through the
// same credential store the KiwiSDR passwords use) and never in the Ft8Config document. Builds without
// QtKeychain keep them for the session only, as that store does. The store is injected, so a test never
// touches the real keychain.

#include "core/KiwiSdrCredentialStore.h"

#include <QObject>
#include <QString>

#include <memory>

namespace AetherSDR {

class Ft8LogSecrets : public QObject {
    Q_OBJECT
public:
    static constexpr const char* kCloudlogKey = "ft8-cloudlog-api-key";
    static constexpr const char* kEqslKey = "ft8-eqsl-password";

    explicit Ft8LogSecrets(std::shared_ptr<IKiwiSdrCredentialStore> store, QObject* parent = nullptr);

    // Reads both from the store; loaded() follows. A value set meanwhile is not overwritten by the read.
    void load();
    bool isLoaded() const { return m_pending == 0 && m_started; }
    bool isPersistent() const { return m_store && m_store->isPersistent(); }

    QString cloudlogApiKey() const { return m_apiKey; }
    QString eqslPassword() const { return m_eqslPassword; }
    // An empty value deletes the entry.
    void setCloudlogApiKey(const QString& key);
    void setEqslPassword(const QString& password);

signals:
    void loaded();
    void storeFailed(const QString& what);

private:
    void readOne(const char* key, QString* into, bool* dirty);
    void writeOne(const char* key, const QString& value);

    std::shared_ptr<IKiwiSdrCredentialStore> m_store;
    QString m_apiKey;
    QString m_eqslPassword;
    bool m_apiKeyDirty = false;
    bool m_passwordDirty = false;
    bool m_started = false;
    int m_pending = 0;
};

} // namespace AetherSDR
