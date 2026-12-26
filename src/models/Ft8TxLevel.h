// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, transmit: the "Pwr" slider's mapping to the generator's
// level. Pure, so a test runs the production expression.
//
// WSJT-X's slider (outAttenuation, widgets/mainwindow.ui:1275-1290) is 0 to 450 tenths of a dB of attenuation below full
// scale (on_outAttenuation_valueChanged, mainwindow.cpp:12879-12900; Modulator.cpp:235).

#include <QString>

#include <algorithm>

namespace AetherSDR::Ft8TxLevel {

inline constexpr int kMinAttenuation = 0;      // tenths of a dB (mainwindow.ui:1275)
inline constexpr int kMaxAttenuation = 450;

[[nodiscard]] constexpr int clampAttenuation(int tenthsDb) noexcept
{
    return std::clamp(tenthsDb, kMinAttenuation, kMaxAttenuation);
}

// The generator's level for a slider value, in dB below full scale.
[[nodiscard]] constexpr float levelDbFs(int outAttenuation) noexcept
{
    return -float(clampAttenuation(outAttenuation)) / 10.0f;
}

// WSJT-X's tooltip (mainwindow.cpp:12879-12890): "Transmit digital gain -x.x dB", or "Tune digital gain" while
// tuning with the Tune memory on.
[[nodiscard]] inline QString tooltip(int outAttenuation, bool tuneGain)
{
    const int a = clampAttenuation(outAttenuation);
    const QString lead = tuneGain ? QStringLiteral("Tune digital gain ") : QStringLiteral("Transmit digital gain ");
    return lead + (a != 0 ? QString::number(-a / 10.0, 'f', 1) : QStringLiteral("0")) + QStringLiteral("dB");
}

} // namespace AetherSDR::Ft8TxLevel
