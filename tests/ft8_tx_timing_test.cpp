// FT8/FT4 transmit: when to key (models/Ft8TxTiming.h) against WSJT-X 3.0.2. Pure: no radio,
// no audio, no clock. Every expected number is worked out from the cited WSJT-X lines.
#include "core/GeneratedTxSource.h"
#include "models/Ft8TxTiming.h"

#include <cstdio>

using namespace AetherSDR;
using namespace AetherSDR::Ft8TxTiming;

namespace {

int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}

// A UTC time in ms since the epoch; the slot grid is anchored at :00 of the minute.
qint64 utcMs(int h, int mi, int s, int ms = 0)
{
    return QDateTime(QDate(2026, 12, 10), QTime(h, mi, s, ms), QTimeZone::utc()).toMSecsSinceEpoch();
}

void constants()
{
    // Modulator.cpp:75-79
    check(audioStartMs(Ft8Mode::Ft8) == 500 && audioStartMs(Ft8Mode::Ft4) == 300,
          "the audio starts 500 ms (FT8) / 300 ms (FT4) into the slot");
    check(overMs(Ft8Mode::Ft8) == 12640 && overMs(Ft8Mode::Ft4) == 5040, "over lengths 12.64 s and 5.04 s");
    check(tailHoldMs() == 200, "PTT drops 200 ms after the audio (ptt0Timer.start(200))");
    check(tailHoldMs(false) == 200 && tailHoldMs(true) == 400, "a TCI radio holds PTT 400 ms after the audio, the others 200");
    static_assert(audioStartMs(Ft8Mode::Ft4) + overMs(Ft8Mode::Ft4) + tailHoldMs(true) + 1000 < 7500, "FT4 unkeys well before the next slot");
    // mainwindow.cpp:12444-12445
    check(txDelayMs(Ft8Mode::Ft8, 0.2) == 200 && txDelayMs(Ft8Mode::Ft8, 0.0) == 0
              && txDelayMs(Ft8Mode::Ft8, 0.35) == 350 && txDelayMs(Ft8Mode::Ft8, -1.0) == 0,
          "FT8 PTT-to-audio delay is the Tx delay setting, never negative");
    check(txDelayMs(Ft8Mode::Ft4, 0.2) == 20 && txDelayMs(Ft8Mode::Ft4, 0.9) == 20,
          "FT4's is 20 ms whatever the setting says");
    check(kDefaultTxDelayS == 0.2, "Tx delay default 0.2 s (Configuration.cpp:2486)");
    check(minimumTimeoutMs(Ft8Mode::Ft8) == 15000 && minimumTimeoutMs(Ft8Mode::Ft4) == 7000,
          "the shortest time-out that leaves an over alone: 15 s FT8, 7 s FT4");
    static_assert(minimumTimeoutMs(Ft8Mode::Ft8) > audioStartMs(Ft8Mode::Ft8) + overMs(Ft8Mode::Ft8) + tailHoldMs(),
                  "the FT8 minimum covers the whole PTT hold");
    static_assert(minimumTimeoutMs(Ft8Mode::Ft4) > audioStartMs(Ft8Mode::Ft4) + overMs(Ft8Mode::Ft4) + tailHoldMs(),
                  "the FT4 minimum covers the whole PTT hold");
}

void timeouts()
{
    // The shared gates (core/GeneratedTxSource.h) at an over's minimum rather than the beacon's 120 s.
    using generatedtx::TimeoutShortfall;
    using generatedtx::timeoutShortfall;
    const int minimum = minimumTimeoutMs(Ft8Mode::Ft8);
    check(timeoutShortfall(0, false, 1, false, minimum) == TimeoutShortfall::None, "both off: nothing is short");
    check(timeoutShortfall(14000, false, 1, false, minimum) == TimeoutShortfall::Radio, "a 14 s radio time-out cuts an FT8 over");
    check(timeoutShortfall(15000, false, 1, false, minimum) == TimeoutShortfall::None, "15 s does not");
    check(timeoutShortfall(0, true, 14, false, minimum) == TimeoutShortfall::Host, "a 14 s host time-out cuts it");
    check(timeoutShortfall(0, true, 15, false, minimum) == TimeoutShortfall::None, "15 s does not");
    check(timeoutShortfall(10000, true, 14, false, minimum) == TimeoutShortfall::Radio, "the radio's is reported first");
    check(timeoutShortfall(0, false, 1, true, minimum) == TimeoutShortfall::HostLatched,
          "transmit held after a time-out is short whatever the durations");
    using generatedtx::SlotDecision;
    check(generatedtx::slotDecision(true, true, true) == SlotDecision::Defer
              && generatedtx::slotDecision(true, false, true) == SlotDecision::StopBusy
              && generatedtx::slotDecision(false, true, false) == SlotDecision::StopTimeout
              && generatedtx::slotDecision(false, true, true) == SlotDecision::Key,
          "the slot gate: busy waits then stops, a short time-out stops, otherwise key");
}

void parity()
{
    // 15:00:00 is slot 0 of its minute: an even slot (the first half of the cycle).
    const qint64 t0 = utcMs(15, 0, 0);
    const qint64 i0 = Ft8ModeInfo::slotIndex(t0, Ft8Mode::Ft8);
    check(isTxSlot(i0, true) && !isTxSlot(i0 + 1, true), "Tx even/1st: :00 and :30 are ours");
    check(!isTxSlot(i0, false) && isTxSlot(i0 + 1, false), "Tx odd: :15 and :45 are ours");
    // FT4: :00 :15 :30 :45 are the first halves of their cycles
    const qint64 j0 = Ft8ModeInfo::slotIndex(t0, Ft8Mode::Ft4);
    check(isTxSlot(j0, true) && !isTxSlot(j0 + 1, true) && isTxSlot(j0 + 2, true),
          "FT4 Tx even/1st: :00, :15, :30, :45");
    check(isTxSlot(j0 + 1, false), "FT4 Tx odd: :07.5, :22.5");
    // The same answer from the UTC-midnight anchor WSJT-X uses
    const qint64 midnight = utcMs(0, 0, 0);
    check(((t0 - midnight) / 15000) % 2 == 0 && ((t0 + 15000 - midnight) / 15000) % 2 == 1,
          "the epoch parity is the midnight-anchored parity");

    check(nextTxSlotStartMs(t0 + 1, Ft8Mode::Ft8, true) == t0 + 30000, "after :00.001, even/1st is next at :30");
    check(nextTxSlotStartMs(t0 + 14999, Ft8Mode::Ft8, true) == t0 + 30000, "from :14.999, still :30");
    check(nextTxSlotStartMs(t0 + 15000, Ft8Mode::Ft8, true) == t0 + 30000, "from :15, :30");
    check(nextTxSlotStartMs(t0 + 29999, Ft8Mode::Ft8, true) == t0 + 30000, "from :29.999, :30");
    check(nextTxSlotStartMs(t0 + 30000, Ft8Mode::Ft8, true) == t0 + 60000, "from :30, the minute");
    check(nextTxSlotStartMs(t0 + 1, Ft8Mode::Ft8, false) == t0 + 15000, "odd: :15");
    check(nextTxSlotStartMs(t0 + 1, Ft8Mode::Ft4, true) == t0 + 15000, "FT4 even: :15");
    check(nextTxSlotStartMs(t0 + 1, Ft8Mode::Ft4, false) == t0 + 7500, "FT4 odd: :07.5");
}

void keyPlans()
{
    const qint64 t0 = utcMs(15, 0, 0);
    const qint64 d = 200;

    // At the slot start: PTT now, the audio 500 ms later (the Tx delay is inside that).
    KeyPlan p = planKey(t0, Ft8Mode::Ft8, true, d);
    check(p.key && p.slotStartMs == t0 && p.preRollMs == 500 && p.skipMs == 0, "FT8 at :00.000: pre-roll 500, no skip");
    check(p.audioEndMs == t0 + 500 + 12640 && p.pttOffMs == t0 + 500 + 12640 + 200,
          "FT8 audio ends at 13.14 s, PTT drops at 13.34 s");

    // 300 ms in: the modulator would start at 500 (300 + 200): exactly on time.
    p = planKey(t0 + 300, Ft8Mode::Ft8, true, d);
    check(p.key && p.preRollMs == 200 && p.skipMs == 0, "FT8 at :00.300: still on time (200 ms of silence)");
    // 400 ms in: modulator at 600 > 500: the head is cut 100 ms, the silence is the Tx delay
    p = planKey(t0 + 400, Ft8Mode::Ft8, true, d);
    check(p.key && p.preRollMs == 200 && p.skipMs == 100, "FT8 at :00.400: 100 ms of the head dropped");
    // a late start: 3 s in
    p = planKey(t0 + 3000, Ft8Mode::Ft8, true, d);
    check(p.key && p.preRollMs == 200 && p.skipMs == 2700, "FT8 at :03.000: 2.7 s dropped (m_ic = (mstr - delay_ms))");
    check(p.audioEndMs == t0 + 13140, "a late start still ends where the slot says");

    // fTR < 0.75: 11.249 s is in, 11.25 s is out
    check(planKey(t0 + 11249, Ft8Mode::Ft8, true, d).key, "FT8 at 74.99%: a start is made");
    check(!planKey(t0 + 11250, Ft8Mode::Ft8, true, d).key, "FT8 at 75%: no start (mainwindow.cpp:7805)");
    check(!planKey(t0 + 14999, Ft8Mode::Ft8, true, d).key, "FT8 at the end of the slot: no start");
    // the last allowed start still ends inside its slot
    p = planKey(t0 + 11249, Ft8Mode::Ft8, true, d);
    check(p.key && p.skipMs == 11249 + 200 - 500 && p.pttOffMs < t0 + 15000,
          "the latest FT8 start (skip 10.949 s) ends before the next slot");

    // The wrong parity: never
    check(!planKey(t0 + 15000, Ft8Mode::Ft8, true, d).key && !planKey(t0 + 15500, Ft8Mode::Ft8, true, d).key,
          "no key in a receive slot");
    p = planKey(t0 + 15000, Ft8Mode::Ft8, false, d);
    check(p.key && p.slotStartMs == t0 + 15000 && p.preRollMs == 500, "odd slots with Tx even/1st off");

    // FT4: 300 ms audio start, 20 ms delay. The 75% window (5.625 s) is moot: from 5.32 s on nothing
    // of a 5.04 s over that nominally ends at 5.34 s is left to send, so no key is made.
    p = planKey(t0, Ft8Mode::Ft4, true, 20);
    check(p.key && p.preRollMs == 300 && p.skipMs == 0 && p.audioEndMs == t0 + 300 + 5040
              && p.pttOffMs == t0 + 5540, "FT4 at :00.000");
    p = planKey(t0 + 400, Ft8Mode::Ft4, true, 20);
    check(p.key && p.preRollMs == 20 && p.skipMs == 120, "FT4 at :00.400: 120 ms dropped");
    check(planKey(t0 + 5319, Ft8Mode::Ft4, true, 20).key && !planKey(t0 + 5320, Ft8Mode::Ft4, true, 20).key,
          "FT4: the last start is the one with a frame left (5.319 s)");
    check(!planKey(t0 + 7500, Ft8Mode::Ft4, true, 20).key && planKey(t0 + 15000, Ft8Mode::Ft4, true, 20).key,
          "FT4 even/1st: :07.5 is a receive slot, :15 is ours");
    check(!planKey(t0 + 5540, Ft8Mode::Ft4, true, 20).key,
          "FT4: once its own over has ended the slot cannot be keyed again");

    // The skip can never reach the end of the message
    p = planKey(t0 + 11249, Ft8Mode::Ft8, true, 2000);
    check(!p.key, "an enormous Tx delay that would skip the whole message keys nothing");
    p = planKey(t0 + 11249, Ft8Mode::Ft8, true, 500);
    check(p.key && p.skipMs == 11249, "the largest Tx delay WSJT-X offers (0.5 s) at the latest start keys with the tail");
}

void watchdog()
{
    Watchdog w;
    check(w.limitMinutes() == 6 && Watchdog::kDefaultMinutes == 6, "default 6 minutes (Configuration.cpp:2625)");
    check(!w.expired(), "fresh: not expired");
    for (int i = 1; i <= 5; ++i) {
        w.minuteElapsed(true);
        check(!w.expired() && w.minutesLeft() == 6 - i, "minutes 1-5: counting down");
    }
    w.minuteElapsed(true);
    check(w.expired() && w.minutesLeft() == 0, "the 6th minute trips it");
    w.minuteElapsed(true);
    check(w.expired() && w.idleMinutes() == 6, "the count stops at the limit");
    w.reset();
    check(!w.expired() && w.idleMinutes() == 0, "an operator action resets it");

    // Enable Tx off: the count is held at zero (update_watchdog_label, :14064)
    w.minuteElapsed(true);
    w.minuteElapsed(true);
    w.minuteElapsed(false);
    check(w.idleMinutes() == 0 && !w.expired(), "with Enable Tx off a minute clears the count");

    // 0 = off
    w.setLimitMinutes(0);
    for (int i = 0; i < 100; ++i) w.minuteElapsed(true);
    check(!w.expired() && w.idleMinutes() == 0, "limit 0 never trips");
    w.setLimitMinutes(2);
    w.minuteElapsed(true);
    check(!w.expired(), "limit 2: one minute is fine");
    w.minuteElapsed(true);
    check(w.expired(), "limit 2: two minutes trips");
    w.setLimitMinutes(-5);
    check(w.limitMinutes() == 0 && !w.expired(), "a negative limit is off");
}

} // namespace

// WSJT-X's m_restart: the new message's lead-in or skip, from the over's slot.
void restartPlans()
{
    const qint64 slot = utcMs(12, 0, 30);
    RestartPlan p = planRestart(slot + 100, slot, Ft8Mode::Ft8);
    check(p.restart && p.preRollMs == 400 && p.skipMs == 0, "restart in the lead-in: the rest of it is silence");
    p = planRestart(slot + 2500, slot, Ft8Mode::Ft8);
    check(p.restart && p.preRollMs == 0 && p.skipMs == 2000, "restart 2 s into the message: its head is dropped");
    p = planRestart(slot + 500 + 12640, slot, Ft8Mode::Ft8);
    check(!p.restart, "restart once the audio has ended: none");
    p = planRestart(slot + 300 + 5039, slot, Ft8Mode::Ft4);
    check(p.restart && p.skipMs == 5039, "FT4: up to the last ms of its 5.04 s");
}

int main()
{
    restartPlans();
    constants();
    timeouts();
    parity();
    keyPlans();
    watchdog();
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
