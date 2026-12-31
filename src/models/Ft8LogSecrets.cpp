// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8LogSecrets.h"

#include <utility>

namespace AetherSDR {

Ft8LogSecrets::Ft8LogSecrets(std::shared_ptr<IKiwiSdrCredentialStore> store, QObject* parent)
    : QObject(parent), m_store(std::move(store)) {}

void Ft8LogSecrets::whenLoaded(QObject* context, std::function<void()> then)
{
    if (m_state == State::Loaded) {
        then();
        return;
    }
    connect(this, &Ft8LogSecrets::loaded, context, std::move(then), Qt::SingleShotConnection);
    if (m_state == State::Reading) return;
    m_state = State::Reading;
    m_pending = 2;
    read(kCloudlogKey, &m_apiKey);
    read(kEqslKey, &m_eqslPassword);
}

void Ft8LogSecrets::read(const char* key, QString* into)
{
    m_store->read(QString::fromLatin1(key), this, [this, into](const KiwiSdrCredentialResult& r) {
        if (r.code == KiwiSdrCredentialResultCode::Success) {
            *into = r.value;
        } else if (r.code == KiwiSdrCredentialResultCode::Error) {
            emit storeFailed(tr("The keychain could not be read: %1").arg(r.error));
        }
        if (--m_pending == 0) {
            m_state = State::Loaded;
            emit loaded();
        }
    });
}

void Ft8LogSecrets::write(const char* key, const QString& value)
{
    const auto done = [this](const KiwiSdrCredentialResult& r) {
        if (r.code == KiwiSdrCredentialResultCode::Error)
            emit storeFailed(tr("The keychain did not take the change: %1").arg(r.error));
    };
    if (value.isEmpty()) {
        m_store->remove(QString::fromLatin1(key), this, done);
    } else {
        m_store->write(QString::fromLatin1(key), value, this, done);
    }
}

void Ft8LogSecrets::setCloudlogApiKey(const QString& key)
{
    m_apiKey = key;
    write(kCloudlogKey, key);
}

void Ft8LogSecrets::setEqslPassword(const QString& password)
{
    m_eqslPassword = password;
    write(kEqslKey, password);
}

} // namespace AetherSDR
