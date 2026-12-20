// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8LogSecrets.h"

namespace AetherSDR {

Ft8LogSecrets::Ft8LogSecrets(std::shared_ptr<IKiwiSdrCredentialStore> store, QObject* parent)
    : QObject(parent), m_store(std::move(store)) {}

void Ft8LogSecrets::readOne(const char* key, QString* into, bool* dirty)
{
    ++m_pending;
    m_store->read(QString::fromLatin1(key), this, [this, into, dirty](const KiwiSdrCredentialResult& r) {
        if (r.code == KiwiSdrCredentialResultCode::Success && !*dirty) *into = r.value;
        else if (r.code == KiwiSdrCredentialResultCode::Error)
            emit storeFailed(tr("The keychain could not be read: %1").arg(r.error));
        if (--m_pending == 0) emit loaded();
    });
}

void Ft8LogSecrets::load()
{
    if (!m_store) return;
    m_started = true;
    readOne(kCloudlogKey, &m_apiKey, &m_apiKeyDirty);
    readOne(kEqslKey, &m_eqslPassword, &m_passwordDirty);
}

void Ft8LogSecrets::writeOne(const char* key, const QString& value)
{
    if (!m_store) return;
    auto done = [this](const KiwiSdrCredentialResult& r) {
        if (r.code == KiwiSdrCredentialResultCode::Error)
            emit storeFailed(tr("The keychain refused the secret: %1").arg(r.error));
    };
    if (value.isEmpty()) m_store->remove(QString::fromLatin1(key), this, done);
    else m_store->write(QString::fromLatin1(key), value, this, done);
}

void Ft8LogSecrets::setCloudlogApiKey(const QString& key)
{
    m_apiKey = key;
    m_apiKeyDirty = true;
    writeOne(kCloudlogKey, key);
}

void Ft8LogSecrets::setEqslPassword(const QString& password)
{
    m_eqslPassword = password;
    m_passwordDirty = true;
    writeOne(kEqslKey, password);
}

} // namespace AetherSDR
