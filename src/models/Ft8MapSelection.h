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

} // namespace Ft8MapSelection

} // namespace AetherSDR
