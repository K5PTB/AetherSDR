// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), item 18: "Import from WSJT-X". Reads a WSJT-X.ini (a COPY of it, in a
// temp directory, through QSettings; the file itself is never written) and lists what the settings window could
// bring in: every key with an Ft8PocConfig equivalent whose value is NOT at WSJT-X v3.0.2's own stored default.
// Pure model: no widgets. The settings window shows the list as a checklist and applies the accepted rows to its
// pending values (apply()); nothing is stored here. Never imported: anything that would transmit or key, the
// rig / CAT / PTT / audio settings, window geometry, the settings of other modes (notImported() says why).
//
// WSJT-X keeps its alternative configurations in the [MultiSettings] group; the current one is at the root
// (MultiSettings.cpp:39-42, 237-304), its name in MultiSettings/CurrentName.
//
// The binary values (FrequenciesForRegionModes_v2, DecodeHighlighting, stations, Region) are QVariants of WSJT-X's
// own types, saved by QDataStream (version Qt_4_0, as QSettings does). They are parsed here by hand from the
// operator<< layouts in WSJT-X's models/ (FrequencyList.cpp, DecodeHighlightingModel.cpp, StationList.cpp); a value
// that fails to parse is listed as "could not be read", unchecked.

#include "models/Ft8PocConfig.h"

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>

namespace AetherSDR {

class Ft8WsjtxImport {
public:
    enum class Secret { None, CloudlogApiKey, EqslPassword };

    // One checklist row.
    struct Item {
        QString id;              // the WSJT-X key (the first of them), unique in a scan
        QString page;            // the settings window's page
        QString name;            // the setting's name in the settings window
        QString wsjtxValue;      // as shown; a secret is masked
        QString currentValue;    // the pending value in the settings window
        QStringList details;     // a list's lines (the "details" expander)
        QString source;          // WSJT-X's file:line of the read and its default
        Secret secret = Secret::None;
        QString secretValue;     // the secret itself (never shown, never in the JSON)
        bool readable = true;    // false: "could not be read", unchecked, nothing to apply
        bool checkedByDefault = true;
        std::function<void(Ft8PocConfig&)> apply;   // empty for a secret or an unreadable row
    };

    // A key of the chosen configuration that was not brought in, and why.
    struct NotImported {
        QString key;
        QString reason;
    };

    struct Scan {
        bool ok = false;
        QString error;                  // when !ok
        QStringList configurations;     // the current one first
        QString configuration;          // the one scanned
        QList<Item> items;
        QList<NotImported> notImported;
    };

    // The secrets an apply() collected: stored by the caller in the keychain (Ft8LogSecrets), never in the config.
    struct Secrets {
        bool hasCloudlogApiKey = false;
        QString cloudlogApiKey;
        bool hasEqslPassword = false;
        QString eqslPassword;
    };

    // WSJT-X's own file for this platform; it may not exist.
    static QString defaultPath();

    // The configurations of the file, the current one first (empty with *error set when it cannot be read).
    static QStringList configurations(const QString& path, QString* error = nullptr);

    // The checklist for `configuration` (empty: the current one). `current` is the pending config, shown beside each
    // value. Without `secretsAvailable` (no keychain) the two secrets are not offered.
    static Scan scan(const QString& path, const QString& configuration, const Ft8PocConfig& current,
                     bool secretsAvailable);

    // Applies the accepted rows to `config` in list order. The caller normalizes.
    static Secrets apply(Ft8PocConfig& config, const QList<Item>& accepted);

    // Every WSJT-X key the table reads (group/key), for the tests and the report.
    static QStringList mappedKeys();
};

} // namespace AetherSDR
