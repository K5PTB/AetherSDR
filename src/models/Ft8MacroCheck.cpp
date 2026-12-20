// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8MacroCheck.h"

#include <QObject>

namespace AetherSDR {

QList<Ft8MacroVerdict> ft8CheckMacros(const QStringList& macros, const QString& mode,
                                      const Ft8MacroEncoder& encoder)
{
    QList<Ft8MacroVerdict> out;
    for (const QString& macro : macros) {
        Ft8MacroVerdict v;
        const QString text = Ft8TxEncoder::normalize(macro);
        if (text.isEmpty()) {
            v.reason = QObject::tr("empty");
        } else if (!encoder) {
            v.reason = QObject::tr("the encoder is not available to check it");
        } else {
            const Ft8TxEncoding e = encoder(mode, text);
            if (e.ok && e.message == text) {
                v.ok = true;
            } else {
                v.reason = e.ok ? QObject::tr("it would be sent as \"%1\"").arg(e.message) : e.error;
            }
        }
        out.append(v);
    }
    return out;
}

} // namespace AetherSDR
