// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, transmit: WSJT-X's respond combo ("CQ: None", "CQ: First", "CQ: Max Dist",
// "CQ: Max dB", "CQ: Min dB": widgets/mainwindow.cpp:1059-1063), stored as "RespondCQ" (1481, 1723). The index
// is what is stored, so the order is fixed.

#include <QString>

namespace AetherSDR {

enum class Ft8Respond { None = 0, First = 1, MaxDist = 2, MaxDb = 3, MinDb = 4, NewOnes = 5 };

inline constexpr int kFt8RespondCount = 6;

inline Ft8Respond ft8RespondFromIndex(int index)
{
    return index >= 0 && index < kFt8RespondCount ? Ft8Respond(index) : Ft8Respond::None;
}

// WSJT-X's combo text.
inline QString ft8RespondText(Ft8Respond r)
{
    switch (r) {
    case Ft8Respond::First: return QStringLiteral("CQ: First");
    case Ft8Respond::MaxDist: return QStringLiteral("CQ: Max Dist");
    case Ft8Respond::MaxDb: return QStringLiteral("CQ: Max dB");
    case Ft8Respond::MinDb: return QStringLiteral("CQ: Min dB");
    case Ft8Respond::NewOnes: return QStringLiteral("CQ: New Ones");
    case Ft8Respond::None: break;
    }
    return QStringLiteral("CQ: None");
}

// Alt+C and the alternate F6 (mainwindow.cpp:3886-3888, 3949-3951): the index goes up by one and wraps to 0
// after 2, so the key never reaches "CQ: Max dB" or "CQ: Min dB" (WSJT-X's own loop, kept).
inline int ft8RespondNextByKey(int index)
{
    const int n = index + 1;
    return n > 2 ? 0 : n;
}

} // namespace AetherSDR
