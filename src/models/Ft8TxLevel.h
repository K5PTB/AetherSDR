// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit (item 12g): the "Pwr" slider's mapping to the generator's
// level. Pure, so a test runs the production expression.
//
// WSJT-X's slider (outAttenuation, widgets/mainwindow.ui:1275-1290) is 0..450 tenths of a dB of digital
// attenuation, default 0 (on_outAttenuation_valueChanged, mainwindow.cpp:12879-12900), from full scale: the
// Modulator's amplitude is 32767 (Modulator/Modulator.cpp:235). So 0 dB here is full scale (0 dBFS peak), on every
// modulation path (Paul, 2026-12-12; before, the WSPR beacon's -3 / -20 dBFS ceiling left a Flex at 1 W sending
// ~30 mW). A slider value below 0 is read as 0, and the generator's floor (-60 dBFS) bounds the other end.

#include <QString>

#include <algorithm>

namespace AetherSDR::Ft8TxLevel {

inline constexpr int kMinAttenuation = 0;      // tenths of a dB (mainwindow.ui:1275)
inline constexpr int kMaxAttenuation = 450;
inline constexpr float kFloorDbFs = -60.0f;    // Ft8TxGenerator clamps to -60..0
inline constexpr float kFullScaleDbFs = 0.0f;  // WSJT-X's 0 dB attenuation

[[nodiscard]] constexpr int clampAttenuation(int tenthsDb) noexcept
{
    return std::clamp(tenthsDb, kMinAttenuation, kMaxAttenuation);
}

// The generator's level for a slider value: full scale less the attenuation, whichever side modulates
// (`hostModulates` is kept for the callers; WSJT-X makes no such distinction).
[[nodiscard]] constexpr float levelDbFs(int outAttenuation, bool /*hostModulates*/) noexcept
{
    const float level = kFullScaleDbFs - float(clampAttenuation(outAttenuation)) / 10.0f;
    return std::clamp(level, kFloorDbFs, kFullScaleDbFs);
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
