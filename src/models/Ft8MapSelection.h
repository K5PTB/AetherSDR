// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9): which of the heard stations the map shows. A station leaves
// the map `ageMinutes` after its last decode; the Display panel's "Show" then narrows what is left
// to the stations a colour rule matched, or to those whose last message was a CQ. Pure, so the
// rule is testable without the window.

#include <QString>

namespace AetherSDR {

namespace Ft8MapSelection {

inline qint64 windowMs(int ageMinutes) { return qint64(ageMinutes) * 60 * 1000; }

// Heard before `nowMs - age`: gone. A station heard exactly `age` ago is still shown.
inline bool expired(qint64 heardMs, qint64 nowMs, int ageMinutes)
{
    return heardMs < nowMs - windowMs(ageMinutes);
}

// `show` is Ft8PocConfig::Map::show: "all", "highlighted" or "cq".
inline bool shown(const QString& show, bool highlighted, bool lastWasCq)
{
    if (show == QLatin1String("highlighted")) return highlighted;
    if (show == QLatin1String("cq")) return lastWasCq;
    return true;
}

// "Sent" view: the theme token for a report's SNR (dB; -999 = not reported, the weakest). Paul's scale: 0 or better,
// -1 to -10, -11 to -15, -16 to -20, below -20.
inline const char* snrToken(int snr)
{
    if (snr >= 0) return "color.map.snr.strong";
    if (snr >= -10) return "color.map.snr.good";
    if (snr >= -15) return "color.map.snr.fair";
    if (snr >= -20) return "color.map.snr.weak";
    return "color.map.snr.faint";
}

} // namespace Ft8MapSelection

} // namespace AetherSDR
