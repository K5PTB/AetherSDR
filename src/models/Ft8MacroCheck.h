// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit: does a Tx macro go out as written? A macro is free
// text (WSJT-X's Tx5 list, Configuration.cpp:2509), and the encoder refuses a free text it would
// have to change: more than 13 characters, a character outside the free-text alphabet. WSJT-X
// keeps such a macro and sends a cut one; this tool never sends one that changed, so the Tx Macros
// page marks it instead (and keeps it). Pure of the tools: the encoder is a parameter.

#include "models/Ft8TxEncoder.h"

#include <QString>
#include <QStringList>

#include <functional>

namespace AetherSDR {

struct Ft8MacroVerdict {
    bool ok = false;
    QString reason;     // when !ok: why it would not go out as written
};

using Ft8MacroEncoder = std::function<Ft8TxEncoding(const QString& mode, const QString& message)>;

// One verdict per macro, in order. An empty macro has nothing to send and is not ok.
QList<Ft8MacroVerdict> ft8CheckMacros(const QStringList& macros, const QString& mode,
                                      const Ft8MacroEncoder& encoder);

} // namespace AetherSDR
