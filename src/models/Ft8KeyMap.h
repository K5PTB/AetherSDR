// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit: the FT8 window's keyboard commands, WSJT-X's
// MainWindow::keyPressEvent (widgets/mainwindow.cpp:3833-4075) and its shortcut list (:5147-5203,
// widgets/mainwindow.ui Alt/Ctrl+1-6). Pure: a key and its modifiers in, a command out. The window
// applies it, and only while it is the active window.
//
// Not ported: the help windows (F1, F3, F5), file decoding (F6, Shift+F6, Ctrl+O), the dial
// nudges (Ctrl+Shift+F11/F12), Alt+D / Shift+D decode again, Alt+O change operator, Ctrl+I /
// Ctrl+L (lookup and the ignore list), Alt+M / Alt+S monitor, Alt+E erase, QMAP.
// Ctrl+F (edit the free text) is left out because AetherSDR's View menu owns Ctrl+F.

#include <Qt>

namespace AetherSDR {

enum class Ft8Key {
    None,
    HaltTx,          // Alt+H
    AbortQso,        // Esc: Halt Tx, then abortQSO
    ClearDx,         // F4
    GenStdMsgs,      // Alt+G
    TxNow,           // Alt+1..6 (and F1..F5 in the alternate bindings): `n`
    TxNext,          // Ctrl+1..6: `n`
    ToggleCall1st,   // Alt+C (F6 in the alternate bindings): steps the respond box (CQ: None, First, Max Dist, back)
    BestSp,          // Alt+B: Best S+P on or off (FT4 only; the panel checks the mode)
    ToggleEnableTx,  // Alt+N
    ToggleTune,      // Alt+T
    TxEven,          // Ctrl+E: Tx even/1st on
    TxOdd,           // Shift+E: off
    Rr73,            // Alt+R: Tx4 RR73
    Rrr,             // Ctrl+R: Tx4 RRR
    LogQso,          // Alt+Q
    OpenSettings,    // F2 (not in the alternate bindings)
    RxShift,         // F11 / F12: `n` is -1 / +1 Hz on Rx
    RxTxShift,       // Ctrl+F11 / Ctrl+F12: Rx and Tx together
    TxShift,         // Shift+F11 / Shift+F12: Tx by 60 Hz (FT8) or 90 Hz (FT4), `n` is the sign
};

struct Ft8KeyCommand {
    Ft8Key key = Ft8Key::None;
    int n = 0;
    bool enableTx = false;   // the alternate F1..F5 also press Enable Tx (auto_tx_mode(true))
};

inline Ft8KeyCommand ft8KeyCommand(int key, Qt::KeyboardModifiers mod, bool alternateBindings)
{
    const bool alt = mod.testFlag(Qt::AltModifier);
    const bool ctrl = mod.testFlag(Qt::ControlModifier);
    const bool shift = mod.testFlag(Qt::ShiftModifier);
    if (key >= Qt::Key_F1 && key <= Qt::Key_F6 && alternateBindings) {
        if (key == Qt::Key_F6) {
            return {Ft8Key::ToggleCall1st, 0, false};
        }
        // F1 is Tx6, F2..F5 are Tx2..Tx5 (:3898-3935); Tx1 has no key.
        const int n = key == Qt::Key_F1 ? 6 : key - Qt::Key_F1 + 1;
        return {Ft8Key::TxNow, n, true};
    }
    switch (key) {
    case Qt::Key_F2:
        return {Ft8Key::OpenSettings, 0, false};
    case Qt::Key_F4:
        return alt ? Ft8KeyCommand{} : Ft8KeyCommand{Ft8Key::ClearDx, 0, false};
    case Qt::Key_F11:
    case Qt::Key_F12: {
        const int sign = key == Qt::Key_F11 ? -1 : 1;
        if (ctrl && shift) {
            return {};
        }
        if (shift) {
            return {Ft8Key::TxShift, sign, false};
        }
        return {ctrl ? Ft8Key::RxTxShift : Ft8Key::RxShift, sign, false};
    }
    case Qt::Key_Escape:
        return {Ft8Key::AbortQso, 0, false};
    case Qt::Key_1: case Qt::Key_2: case Qt::Key_3:
    case Qt::Key_4: case Qt::Key_5: case Qt::Key_6:
        if (alt) {
            return {Ft8Key::TxNow, key - Qt::Key_0, false};
        }
        if (ctrl) {
            return {Ft8Key::TxNext, key - Qt::Key_0, false};
        }
        return {};
    case Qt::Key_B: return alt ? Ft8KeyCommand{Ft8Key::BestSp, 0, false} : Ft8KeyCommand{};
    case Qt::Key_C: return alt ? Ft8KeyCommand{Ft8Key::ToggleCall1st, 0, false} : Ft8KeyCommand{};
    case Qt::Key_E:
        if (shift) {
            return {Ft8Key::TxOdd, 0, false};
        }
        return ctrl ? Ft8KeyCommand{Ft8Key::TxEven, 0, false} : Ft8KeyCommand{};
    case Qt::Key_G: return alt ? Ft8KeyCommand{Ft8Key::GenStdMsgs, 0, false} : Ft8KeyCommand{};
    case Qt::Key_H: return alt ? Ft8KeyCommand{Ft8Key::HaltTx, 0, false} : Ft8KeyCommand{};
    case Qt::Key_N: return alt ? Ft8KeyCommand{Ft8Key::ToggleEnableTx, 0, false} : Ft8KeyCommand{};
    case Qt::Key_Q: return alt ? Ft8KeyCommand{Ft8Key::LogQso, 0, false} : Ft8KeyCommand{};
    case Qt::Key_T: return alt ? Ft8KeyCommand{Ft8Key::ToggleTune, 0, false} : Ft8KeyCommand{};
    case Qt::Key_R:
        if (alt) {
            return {Ft8Key::Rr73, 0, false};
        }
        return ctrl ? Ft8KeyCommand{Ft8Key::Rrr, 0, false} : Ft8KeyCommand{};
    default:
        return {};
    }
}

// The Tx offset step of Shift+F11 / Shift+F12 (:3972, :3988).
constexpr int ft8TxShiftHz(bool ft4) { return ft4 ? 90 : 60; }

} // namespace AetherSDR
