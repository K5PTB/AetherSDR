#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit: WSJT-X's "blind QSY" test for a band change made in
// the tool (MainWindow::band_changed, widgets/mainwindow.cpp:12090-12100). Enable Tx survives a QSY
// that leaves the Tx signal where the new waterfall can still show it, and goes off when it does
// not. Pure.

#include <QtGlobal>

namespace AetherSDR {

// The Tx signal sits at oldDialHz + txOffsetHz; the new waterfall covers newDialHz + startHz up to
// newDialHz + startHz + spanHz (the interval is open at its top, as in WSJT-X). True: the QSY is
// blind, so Halt Tx and Enable Tx off.
constexpr bool ft8BlindQsy(qint64 oldDialHz, qint64 newDialHz, int txOffsetHz, int startHz, int spanHz)
{
    const qint64 txRf = oldDialHz + txOffsetHz;
    return newDialHz + startHz > txRf || newDialHz + startHz + spanHz <= txRf;
}

} // namespace AetherSDR
