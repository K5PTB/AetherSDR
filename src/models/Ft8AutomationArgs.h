// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), automation support: the argument text of the bridge's `ft8` verb.
// The bare request line is split on spaces without quote handling, so the verb takes everything after
// its action as one string and reads it here. Pure.
//
//   ft8 replay <path> [--all]
//   ft8 inject "<message>" [--snr N] [--dt S] [--hz N] [--slot next|this]

#include "Ft8PocConfig.h"

#include <QJsonObject>
#include <QString>

namespace AetherSDR {
namespace Ft8AutomationArgs {

struct Replay {
    QString path;
    bool all = false;
};

struct Inject {
    QString message;
    int snr = -10;
    double dt = 0.0;
    int hz = -1;               // -1: the Rx offset
    bool nextSlot = false;     // --slot next; "this" (the default) is the slot in progress
};

bool parseReplay(const QString& text, Replay* out, QString* error);
bool parseInject(const QString& text, Inject* out, QString* error);

// `get ft8 config`: the effective settings as the snapshot shows them. No value whose key names a secret and no
// credentials in a URL (the API key and the eQSL password never are in the document: they are in the keychain);
// the two secrets appear as "set" or "not set" under `secrets`.
QJsonObject redactSecrets(const QJsonObject& object);
QJsonObject configSnapshot(const Ft8PocConfig& config, bool cloudlogKeySet, bool eqslPasswordSet);

} // namespace Ft8AutomationArgs
} // namespace AetherSDR
