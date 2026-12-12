#pragma once
// A window whose transmitter is its own (the FT8/FT4 window) sets this property on itself: while it is the active
// window, the app-wide keyboard keying (Space PTT hold, the CW key shortcuts) takes no key press, so a stray key there
// never keys the radio outside that window's own transmit path. A release still un-keys a hold begun elsewhere.
// WSJT-X has no keyboard PTT at all (Paul, 2026-12-12: Space keyed MOX with the FT8 window focused).

#include <QApplication>
#include <QWidget>

namespace AetherSDR {

inline constexpr char kBlocksKeyboardKeyingProperty[] = "aetherBlocksKeyboardKeying";

[[nodiscard]] inline bool blocksKeyboardKeying(const QWidget* active)
{
    return active && active->window() && active->window()->property(kBlocksKeyboardKeyingProperty).toBool();
}

} // namespace AetherSDR
