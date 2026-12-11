#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit (item 12g): the "Pwr" slider's mapping to the generator's
// level. Pure, so a test runs the production expression.
//
// WSJT-X's slider (outAttenuation, widgets/mainwindow.ui:1275-1290) is 0..450 tenths of a dB of digital
// attenuation, default 0 (on_outAttenuation_valueChanged, mainwindow.cpp:12879-12900). Here 0 dB is the WSPR
// beacon's default level for the modulation path in use (gui/PskBeaconLevelPolicy.h: -3 dBFS when we modulate,
// -20 dBFS when the radio does) and Pwr only attenuates from it, so the level can never exceed the policy's:
// a slider value below 0 is read as 0, and the generator's own floor (-60 dBFS) bounds the other end.

#include "gui/PskBeaconLevelPolicy.h"

#include <QString>

#include <algorithm>

namespace AetherSDR::Ft8TxLevel {

inline constexpr int kMinAttenuation = 0;      // tenths of a dB (mainwindow.ui:1275)
inline constexpr int kMaxAttenuation = 450;
inline constexpr float kFloorDbFs = -60.0f;    // Ft8TxGenerator clamps to -60..-3

[[nodiscard]] constexpr int clampAttenuation(int tenthsDb) noexcept
{
    return std::clamp(tenthsDb, kMinAttenuation, kMaxAttenuation);
}

// The generator's level for a slider value, on the path in use. `hostModulates` is
// TransmitModel::hostModulation() (see PskBeaconLevelPolicy.h for why not the engine's flag).
[[nodiscard]] constexpr float levelDbFs(int outAttenuation, bool hostModulates) noexcept
{
    const float ceiling = float(psk::beaconLevelDefaultDbFs(hostModulates));
    const float level = ceiling - float(clampAttenuation(outAttenuation)) / 10.0f;
    return std::clamp(level, kFloorDbFs, ceiling);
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
