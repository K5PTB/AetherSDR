#pragma once

#include <QObject>
#include <QString>

#include <functional>
#include <optional>

namespace AetherSDR::xiegu {

// The X6200 Panel pairing token for one radio (docs/x6200-panel-controls.md section 7).
// The token lives in the OS keychain under SettingsCredentialPolicy::kX6200Credential,
// keyed by x6200CredentialId(host, port), and in a session cache so a reconnect never
// waits on the keychain or prompts twice. Never in settings, never logged. Without a
// keychain the token lasts for this session only. Main thread only.
class X6200Credentials {
public:
    // The cached token, if one was read or saved this session.
    [[nodiscard]] static std::optional<QString> session(const QString& id);
    static void setSession(const QString& id, const QString& token);
    static void clearSession(const QString& id);

    // Reads the token into the cache unless it is cached already. done(token or
    // nullopt) runs on context's thread; nothing runs if context is gone.
    static void load(const QString& id, QObject* context,
                     std::function<void(std::optional<QString>)> done);
    // Caches the token at once, then writes the keychain. done(persisted) on context.
    static void save(const QString& id, const QString& token, QObject* context,
                     std::function<void(bool persisted)> done = {});
    // Forgets it here: cache and keychain. The radio's own list changes only by
    // `unpair`, a browser admin's revoke, or Forget all on the radio.
    static void forget(const QString& id);

    [[nodiscard]] static bool persistentStoreAvailable();
};

}  // namespace AetherSDR::xiegu
