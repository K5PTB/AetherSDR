// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool: what a WSJT-X.ini could bring into the settings. scan() lists each setting that is not at WSJT-X
// 3.0.2's own default and that this tool has too; the settings window shows the list (gui/Ft8ImportDialog) and apply()
// takes the chosen ones. The file is only read.
//
// Never offered: "Accept UDP requests", which lets another program into this window; the radio, CAT, PTT and audio
// settings; window layout; other modes. Scan::left has every such key with the reason.

#include "models/Ft8ToolConfig.h"

#include <QList>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

namespace AetherSDR {

class Ft8WsjtxImport {
public:
    // What goes to the keychain (Ft8LogSecrets) and not into the settings.
    struct Secrets {
        std::optional<QString> cloudlogApiKey;
        std::optional<QString> eqslPassword;
    };

    struct Item {
        QString key;             // WSJT-X's, "Group/Key"; the first one, where several make a setting
        QString page;            // the settings window's page, and the setting's name there
        QString name;
        QString theirs;          // the two values as text. A secret's is not shown
        QString ours;
        QStringList details;     // a list's entries
        bool checked = true;     // at first: not for a secret
        std::function<void(Ft8ToolConfig&, Secrets&)> apply;   // empty: the value could not be read
    };

    struct Left {
        QString key;
        QString reason;
    };

    struct Scan {
        QString error;                  // empty: the file was read
        QStringList configurations;     // WSJT-X's Configurations menu, the current one first
        QString configuration;          // the one listed
        QList<Item> items;              // in the order of the settings window's pages
        QList<Left> left;
    };

    // WSJT-X's own file on this system, there or not.
    static QString defaultPath();

    // `configuration` empty: the current one. `ours` is what the settings window holds now. Without `keepsSecrets` the
    // two secrets are not offered.
    static Scan scan(const QString& path, const QString& configuration, const Ft8ToolConfig& ours, bool keepsSecrets);

    // The caller normalizes the result.
    static Secrets apply(Ft8ToolConfig& config, const QList<Item>& chosen);
};

} // namespace AetherSDR
