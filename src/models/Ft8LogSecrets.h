// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, logging: the Cloudlog / Wavelog API key and the eQSL password. They are in the system keychain, through
// the store the KiwiSDR passwords use, and never in the settings file. A build without a keychain keeps them until the
// app closes. The store is read only when something needs a secret, so nobody is asked to unlock the keychain for a
// feature they don't use.

#include "core/KiwiSdrCredentialStore.h"

#include <QObject>
#include <QString>

#include <functional>
#include <memory>

namespace AetherSDR {

class Ft8LogSecrets : public QObject {
    Q_OBJECT
public:
    static constexpr const char* kCloudlogKey = "ft8-cloudlog-api-key";
    static constexpr const char* kEqslKey = "ft8-eqsl-password";

    explicit Ft8LogSecrets(std::shared_ptr<IKiwiSdrCredentialStore> store, QObject* parent = nullptr);

    // Runs `then` once both secrets have been read: now, or after reading them.
    void whenLoaded(QObject* context, std::function<void()> then);
    bool isPersistent() const { return m_store->isPersistent(); }

    // Empty until loaded.
    QString cloudlogApiKey() const { return m_apiKey; }
    QString eqslPassword() const { return m_eqslPassword; }
    // An empty value deletes the entry.
    void setCloudlogApiKey(const QString& key);
    void setEqslPassword(const QString& password);

signals:
    void loaded();
    void storeFailed(const QString& text);

private:
    enum class State { NotRead, Reading, Loaded };
    void read(const char* key, QString* into);
    void write(const char* key, const QString& value);

    std::shared_ptr<IKiwiSdrCredentialStore> m_store;
    State m_state{State::NotRead};
    int m_pending{0};
    QString m_apiKey;
    QString m_eqslPassword;
};

} // namespace AetherSDR
