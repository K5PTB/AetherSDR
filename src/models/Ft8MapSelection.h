// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool: which of the heard stations the map shows. A station leaves
// the map `ageMinutes` after its last decode; the Display panel's "Show" then narrows what is left
// to the stations a color rule matched, or to those whose last message was a CQ. Pure, so the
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

// `show` is Ft8ToolConfig::Map::show: "all", "highlighted" or "cq".
inline bool shown(const QString& show, bool highlighted, bool lastWasCq)
{
    if (show == QLatin1String("highlighted")) return highlighted;
    if (show == QLatin1String("cq")) return lastWasCq;
    return true;
}

// The theme token for the SNR a station reported for my signal (dB; -999: not reported, shown as the weakest).
inline const char* snrToken(int snr)
{
    if (snr >= 0) return "color.map.snr.strong";
    if (snr >= -10) return "color.map.snr.good";
    if (snr >= -15) return "color.map.snr.fair";
    if (snr >= -20) return "color.map.snr.weak";
    return "color.map.snr.faint";
}

// "Live" for reports of my signal: does this one belong to my over in the slot that began at slotS? A report says
// when the transmission began, or only when the receiver decoded it, which can be after the slot. Neither can be
// later than the slot after it, and my next over is no earlier than the one after that.
inline bool ofMyOver(qint64 reportS, qint64 slotS, double slotLenS)
{
    return slotS > 0 && reportS >= slotS - 1 && double(reportS) < double(slotS) + 2 * slotLenS - 1;
}

} // namespace Ft8MapSelection

} // namespace AetherSDR
