// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, transmit: WHEN to key, from WSJT-X 3.0.2. Pure: numbers
// in, numbers out, nothing here touches a radio, an audio device or a clock.
//
//   which slots we transmit in   widgets/mainwindow.cpp:7664-7679, 7715 (tx1 / tx2 within the
//                                two-slot cycle; "Tx even/1st" is m_txFirst, :7676, :8622-8624)
//   how late a start is allowed  mainwindow.cpp:7805 (fTR < 0.75, "Allow late starts")
//   PTT first, audio later       mainwindow.cpp:7830-7870 (PTT at the slot, then
//                                handle_transceiver_update:12443-12447 starts the modulator
//                                after Tx delay; 20 ms for FT4)
//   where the audio starts       Modulator/Modulator.cpp:75-79 (500 ms FT8, 300 ms FT4 into the
//                                slot), :88-104 (silent frames, and m_ic for a late start)
//   when PTT drops               mainwindow.cpp:8564-8582 (stopTx: ptt0Timer 200 ms after the
//                                audio ends, then stopTx2 lowers PTT, :1019-1020)
//   the Tx watchdog              mainwindow.cpp:1385-1414 (a count per UTC minute), :14035-14075
//                                (tx_watchdog, update_watchdog_label), :7788-7791 (the trip)

#include "Ft8Mode.h"

#include <QtGlobal>

namespace AetherSDR {

namespace Ft8TxTiming {

// Modulator.cpp:75-79: the audio's nominal start, ms into the slot.
constexpr qint64 audioStartMs(Ft8Mode mode) { return mode == Ft8Mode::Ft4 ? 300 : 500; }
// The audio's length: 79 * 0.16 s (FT8), 105 * 0.048 s (FT4) (Ft8TxWaveform).
constexpr qint64 overMs(Ft8Mode mode) { return mode == Ft8Mode::Ft4 ? 5040 : 12640; }
// mainwindow.cpp:8578, ptt0Timer.start(200): PTT drops this long after the audio ends.
constexpr qint64 tailHoldMs() { return 200; }
// POTA build only: over a TCI server the audio reaches the air up to 0.35 s late, so PTT is held longer there.
constexpr qint64 tailHoldMs(bool tciRadio) { return tciRadio ? 400 : tailHoldMs(); }
// mainwindow.cpp:7805: a start later than this fraction of the slot is not made.
constexpr double kMaxLateFraction = 0.75;
// mainwindow.cpp:12444-12445: the PTT-to-audio delay, the Tx delay setting for FT8 and 20 ms for FT4.
// WSJT-X's Tx delay setting: Configuration.cpp:2486, default 0.2 s.
constexpr double kDefaultTxDelayS = 0.2;
constexpr qint64 txDelayMs(Ft8Mode mode, double txDelayS)
{
    return mode == Ft8Mode::Ft4 ? 20 : qint64(1000.0 * (txDelayS < 0.0 ? 0.0 : txDelayS));
}

// Whether `slotIndex` is one we transmit in: "Tx even/1st" is the first half of each
// two-slot cycle (mainwindow.cpp:7715, t2p in [tx1, tx2) with tx1 = 0), else the second.
// The cycle is anchored at UTC midnight in WSJT-X; 86 400 000 ms is a whole number of
// two-slot cycles for both modes, so the epoch gives the same parity.
constexpr bool isTxSlot(qint64 slotIndex, bool txFirst) { return ((slotIndex & 1) == 0) == txFirst; }

// The start of the first Tx slot that begins after `nowMs`.
constexpr qint64 nextTxSlotStartMs(qint64 nowMs, Ft8Mode mode, bool txFirst)
{
    qint64 index = Ft8ModeInfo::slotIndex(nowMs, mode) + 1;
    if (!isTxSlot(index, txFirst)) ++index;
    return index * Ft8ModeInfo::slotMs(mode);
}

// What to do about the slot we are in, at `nowMs`, if we were to key now.
struct KeyPlan {
    bool key = false;            // key now (false: wait for the next Tx slot)
    qint64 slotStartMs = 0;      // the slot this over belongs to
    qint64 preRollMs = 0;        // silence before the first sample, from the key
    qint64 skipMs = 0;           // the head of the message dropped for a late start
    qint64 audioEndMs = 0;       // absolute time the audio ends (nominal)
    qint64 pttOffMs = 0;         // absolute time PTT should drop
};

// WSJT-X keys PTT when `m_bTxTime and fTR < 0.75` (mainwindow.cpp:7805), starts the modulator
// txDelay after PTT is up, and the modulator (Modulator.cpp:88-104) sends silence until the
// audio's nominal start, or, started later than that, skips the head of the message:
//   mstr   = ms into the slot when the modulator starts (here key time + txDelay)
//   silent = audioStart - mstr   when positive
//   m_ic   = mstr - audioStart   otherwise
// The pump starts at the key rather than at the modulator start, so the pre-roll includes the
// Tx delay: preRoll = max(audioStart, now + txDelay - slotStart) - (now - slotStart).
constexpr KeyPlan planKey(qint64 nowMs, Ft8Mode mode, bool txFirst, qint64 txDelayMsValue)
{
    KeyPlan p;
    const qint64 slotMs = Ft8ModeInfo::slotMs(mode);
    const qint64 index = Ft8ModeInfo::slotIndex(nowMs, mode);
    p.slotStartMs = index * slotMs;
    if (!isTxSlot(index, txFirst)) return p;
    const qint64 mstr = nowMs - p.slotStartMs;
    // fTR < 0.75 in integer ms: mstr < 0.75 * slot.
    if (double(mstr) >= kMaxLateFraction * double(slotMs)) return p;
    const qint64 nominal = audioStartMs(mode);
    const qint64 earliest = mstr + txDelayMsValue;            // modulator start, in slot time
    const qint64 actual = earliest > nominal ? earliest : nominal;
    // Nothing of the message would be left to send: do not key for it (cannot happen with the
    // settings WSJT-X allows, a Tx delay of 0 to 0.5 s).
    if (actual - nominal >= overMs(mode)) return p;
    p.key = true;
    p.preRollMs = actual - mstr;
    p.skipMs = actual - nominal;
    p.audioEndMs = p.slotStartMs + nominal + overMs(mode);
    p.pttOffMs = p.audioEndMs + tailHoldMs();
    return p;
}

// A message changed during an over (WSJT-X's m_restart: mainwindow.cpp:6051, 6115, 8751-8816, 9446). WSJT-X makes
// the new tones (:7880) and the modulator plays on from the same sample, so the new message takes over at the same
// point in the slot and PTT stays up; the receiver has lost the head of it, as with a late start. Here: the new
// message's lead-in or skip, from the over's slot and the clock. No restart once the message's audio has ended.
struct RestartPlan {
    bool restart = false;
    qint64 preRollMs = 0;        // still in the lead-in: silence before the first sample
    qint64 skipMs = 0;           // the head of the new message dropped
};
constexpr RestartPlan planRestart(qint64 nowMs, qint64 slotStartMs, Ft8Mode mode)
{
    RestartPlan p;
    const qint64 into = nowMs - (slotStartMs + audioStartMs(mode));   // ms into the message's audio
    if (into >= overMs(mode)) return p;
    p.restart = true;
    if (into < 0) p.preRollMs = -into;
    else p.skipMs = into;
    return p;
}

// The shortest radio / host time-out that leaves a whole over alone: PTT is up from the slot
// start to the end of the tail, rounded up to a second, plus a second. FT8 15 s, FT4 7 s.
constexpr int minimumTimeoutMs(Ft8Mode mode)
{
    const qint64 holdMs = audioStartMs(mode) + overMs(mode) + tailHoldMs();
    return int(((holdMs + 999) / 1000 + 1) * 1000);
}

// WSJT-X's Tx watchdog (Configuration.cpp:2625 "TxWatchdog", default 6 minutes, 0 = off).
// It counts the UTC minutes that pass while Enable Tx is on without an operator action; the
// operator's key or mouse press (mainwindow.cpp:4339-4346) and a message that differs from the
// last one sent (:8187-8191) reset it, and so does Enable Tx being off (:14064). At the limit
// transmit is disabled, mid-over if need be (:7788-7791, :14035-14050).
class Watchdog {
public:
    static constexpr int kDefaultMinutes = 6;
    void setLimitMinutes(int minutes) { m_limit = minutes < 0 ? 0 : minutes; if (m_limit == 0) m_idle = 0; }
    int limitMinutes() const { return m_limit; }
    void reset() { m_idle = 0; }
    // A UTC minute boundary passed (the minuteTimer, on_the_minute, mainwindow.cpp:1294-1295, 1385-1414).
    void minuteElapsed(bool enableTxOn)
    {
        if (m_limit <= 0) { m_idle = 0; return; }
        if (m_idle < m_limit) ++m_idle;
        if (!enableTxOn) m_idle = 0;
    }
    // The trip, checked while transmitting or enabled (guiUpdate, mainwindow.cpp:7788-7791).
    bool expired() const { return m_limit > 0 && m_idle >= m_limit; }
    int idleMinutes() const { return m_idle; }
    int minutesLeft() const { return m_limit > 0 ? m_limit - m_idle : 0; }
private:
    int m_limit = kDefaultMinutes;
    int m_idle = 0;
};

} // namespace Ft8TxTiming

} // namespace AetherSDR
