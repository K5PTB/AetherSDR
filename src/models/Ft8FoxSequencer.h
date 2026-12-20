// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), item 15, transmit: the Fox's QSO engine, the Hound queues of WSJT-X 3.0.2's
// FT8 DXpedition mode. PURE: no radio, no audio, no widgets, no timers. It never keys anything; it says what the
// next over should carry and the caller (the transmit engine) decides whether it is sent. A port of
//
//   the Hound callers      lib/decoder.f90:1160-1189, 1626-1700 (what jt9 writes to houndcallers.txt: a decode of a
//                          message to us from a call, with a grid or none, above 1000 Hz, kept for 2 minutes);
//                          houndCallers 14573 (the filters), sortHoundCalls 14388 (the sort orders)
//   selectHound            14541    doubleClickOnFoxQueue 14966 (delete, Alt: to the top)
//   doubleClickOnFoxInProgress 15003 (time a Hound out)    foxQueueTopCallCommand 15018
//   foxRxSequencer         14667    a Hound's "R+report" (R-report): its report is kept for the log
//   foxTxSequencer         14704    which messages go in the slots of the next over, the RR73s first
//   foxGenWaveform         15033    the message of a slot (the waveform is Ft8FoxWaveform's)
//   FoxReset               14291    updateFoxQSOsInProgressDisplay 14690
//
// A transmission is PLANNED a moment before the slot (freeze()), and COMMITTED only when the over really starts
// (commit()): WSJT-X changes its queues at the start of the over, so a Halt in between leaves them as they were.
// Between the two the sequencer holds what arrives (decodes, the operator's queue edits) and applies it after the
// commit, or at once on abandon(). The plan works on a copy of the queues; the commit swaps the copy in.
//
// Not ported: SuperFox (n slots of 5, "sfox_tx", the OTP message) and FOX_OTP's verification (it contacts a server);
// the user-defined "Score" sort column (an external application fills it; it is "-" here and the sort is stable
// on the call); foxTest (the Alt+X self-test from steps.txt); the FoxQSO.txt diagnostic file; "Show Already Worked"
// (cbRxAll in Fox mode: the line it guards, 14629, can never be reached after the test at 14623).

#include "models/Ft8FoxLog.h"

#include <QDateTime>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

namespace AetherSDR {

// One Hound in the "stations calling" list: the columns "Call Grid dB Freq Dist Age Cont Score".
struct Ft8HoundCaller {
    QString call;
    QString grid;           // empty: none ("....")
    int snr = 0;
    int freq = 0;
    int distKm = 9999;
    int age = 0;            // 30 s periods since the call was heard, 0..4
    QString continent;
    bool operator==(const Ft8HoundCaller&) const = default;
};

// A Hound in the queue: "call, report to send, grid".
struct Ft8HoundQueued {
    QString call;
    QString rpt;            // "+05", "-12"
    QString grid;
    bool operator==(const Ft8HoundQueued&) const = default;
};

// A Hound being worked ("In Progress"): m_foxQSO's FoxQSO.
struct Ft8FoxQso {
    QString grid;
    QString sent;           // report sent to the Hound
    QString rcvd;           // report received from it ("" until its R+report arrives)
    int ncall = 0;          // times the report was sent
    int nRR73 = 0;          // times RR73 was sent
    int tFoxRrpt = -1;      // the Tx cycle counter when its R+report arrived
    int tFoxTxRR73 = -1;    // ... when RR73 was sent
    bool operator==(const Ft8FoxQso&) const = default;
};

// The state the plan changes (everything of foxTxSequencer / foxRxSequencer / selectHound).
struct Ft8FoxState {
    QMap<QString, Ft8FoxQso> qso;           // m_foxQSO, in call order (QMap's)
    QStringList inProgress;                 // m_foxQSOinProgress
    QList<Ft8HoundQueued> queue;            // m_houndQueue
    QMap<QString, QString> loggedByFox;     // m_loggedByFox: call -> "20m 40m "
    int tFoxTx = 0;                         // Tx cycles
    int tFoxTx0 = 0;                        // the cycle of the last CQ in a slot
    int tFoxTxSinceCQ = 999;
};

struct Ft8FoxSettings {
    QString myCall;
    QString myGrid;
    int nSlots = 3;                 // sbNslots
    int nList = 12;                 // sbNlist
    int houndSort = 3;              // comboBoxHoundSort: Random, Call, Grid, S/N, Distance, Age, Continent, Score
    bool workDupes = false;         // cbWorkDupes
    bool moreCQs = false;           // cbMoreCQs
    bool sendFreeText = false;      // cbSendMsg
    QString freeText;               // m_freeTextMsg0, 13 characters
    QString cq = QStringLiteral("CQ");   // comboBoxCQ: "CQ", "CQ NA", "CQ 3", ...
    QString band;                   // m_lastBand: "20m"
};

// One slot of an over.
struct Ft8FoxSlot {
    QString message;
    QString rr73Hound;              // the Hound this slot sends RR73 to (and logs)
    QString reportHound;            // the Hound it sends a report to
    bool cq = false;
    bool freeText = false;
};

// A QSO to log when the over starts (hc1 of foxTxSequencer, 14852-14879).
struct Ft8FoxToLog {
    QString call;
    QString grid;
    QString sent;
    QString rcvd;
    QString band;
    bool dupe = false;              // already logged on this band: noted, not logged again
    bool added = false;             // the Fox log took it (so the normal log is to follow)
    bool simulated = false;         // a simulated Hound: not in the Fox log
};

struct Ft8FoxPlan {
    QList<Ft8FoxSlot> overSlots;
    bool valid = false;
    // The messages joined by '|', the form the transmit engine's provider returns: "" when there are none.
    QString joined() const;
};

class Ft8FoxSequencer {
public:
    static constexpr int kMaxHoundsInQueue = 10;    // MAX_HOUNDS_IN_QUEUE (mainwindow.h:67)
    static constexpr int kMaxStrikes = 3;           // m_maxStrikes
    static constexpr int kMaxFoxWait = 3;           // m_maxFoxWait
    static constexpr int kCqEvery = 10;             // m_foxCQtime: a CQ at least every 10 overs ("5 minutes")
    static constexpr int kMaxDb = 70;               // m_max_dB
    static constexpr int kRemoveAfterMs = 13000;    // the In Progress row of a logged Hound goes after 13 s (14872)
    static constexpr int kCallerMaxAge = 4;         // houndcallers.txt keeps a call 4 periods of 30 s (decoder.f90:1169)

    using Clock = std::function<QDateTime()>;
    using Random = std::function<double()>;         // [0, 1), for the Random sort and nothing else
    using Continent = std::function<QString(const QString& call)>;   // "AF" .. "UN"; empty: unknown

    Ft8FoxSequencer() = default;

    void setSettings(const Ft8FoxSettings& s) { m_s = s; }
    const Ft8FoxSettings& settings() const { return m_s; }
    void setClock(Clock c) { m_clock = std::move(c); }
    void setRandom(Random r) { m_random = std::move(r); }
    void setContinent(Continent c) { m_continent = std::move(c); }
    // The Fox log the commit writes to (not owned; none: nothing is logged).
    void setLog(Ft8FoxLog* log) { m_log = log; }
    // A Hound heard only in a simulated decode: its QSO is not put in the Fox log (it is reported as logged, so the
    // caller sends it to the test log, which is where a simulated QSO goes).
    void setSimulated(std::function<bool(const QString& call)> simulated) { m_simulated = std::move(simulated); }

    // ---- what arrives (each is held while a plan is frozen) ----
    // A decode (the whole slot's, in jt9's order). `slotStartMs` is its slot; `freq` its audio offset.
    void onDecode(const QString& message, int snr, int freq, qint64 slotStartMs);
    // The decoder's stage/slot is over: callers older than 2 minutes go (houndcallers.txt is rewritten).
    void endOfDecodePeriod(qint64 slotStartMs);
    // A band change, or Reset: the queues are dropped, and the decodes of the period in progress are not used.
    void reset();
    // The operator: add a caller to the queue (selectHound; top = Alt), delete from the queue, put on top, time a
    // Hound out of In Progress. selectHound is refused (false) with 10 in the queue or a call already queued.
    bool selectHound(const QString& call, bool top = false);
    void removeFromQueue(const QString& call);
    void moveToTop(const QString& call);
    void timeOut(const QString& call);

    // ---- the over ----
    // The plan for the next over, frozen: held until commit() or abandon(). The same plan comes back until then.
    const Ft8FoxPlan& freeze();
    // The plan an over would carry now, without freezing (the Enable Tx check, the display).
    Ft8FoxPlan preview() const;
    bool frozen() const { return m_frozen; }
    // The over started: the plan's changes are made and its QSOs logged; the list of what was logged is returned.
    QList<Ft8FoxToLog> commit();
    // The over did not start (Halt, a missed slot): the plan is dropped, what was held is applied.
    void abandon();
    // The clock: In Progress rows of logged Hounds go after 13 s.
    void tick();

    // ---- what the windows show ----
    const Ft8FoxState& state() const { return m_state; }
    // The callers list as houndCallers() would show it now: filtered (not queued, not in progress, not worked on
    // this band unless "Allow Dupes", the directed CQ) and sorted, the first nList.
    QList<Ft8HoundCaller> callers(const QDateTime& now) const;
    int callersCount() const;                       // the Fox log window's "Callers": all calls heard, before filtering
    QStringList inProgressRows() const;             // "call         ncall (rx)"
    static QString queueRow(const Ft8HoundQueued& q);
    // The text of a slot (foxGenWaveform's fm), for the display of what was sent.
    static QString baseCall(const QString& call);

    // The report string selectHound makes of a SNR text: "+05", "-12".
    static QString reportText(const QString& snr);
    // The report as a dual "call RR73; call <Fox> rpt" message can carry it: even, -30 .. +32.
    static QString dualReport(const QString& report);

    // "Don't allow Fox mode in any of the default FT8 sub-bands" (mainwindow.cpp:7750-7773): a dial frequency within
    // 3 kHz of 1.840, 3.573, 7.074, 10.136, 14.074, 18.100, 21.074, 24.915, 28.074 or 50.313 MHz. (WSJT-X's loop stops one
    // short and never checks 70.154 MHz; so does this.)
    static bool onFtEightFrequency(double dialMhz);

    // The Tx cycle counter and CQ bookkeeping, for tests.
    int txCycles() const { return m_state.tFoxTx; }

private:
    struct Heard {
        QString call, grid;
        int snr = 0, freq = 0;
        qint64 n30 = 0;             // slot start / 30 s
    };

    void apply(const std::function<void(Ft8FoxState&)>& op);
    Ft8FoxPlan plan(Ft8FoxState& s, QList<Ft8FoxToLog>* toLog) const;
    void rxReport(Ft8FoxState& s, const QString& houndCall, const QString& rptRcvd) const;
    QDateTime now() const { return m_clock ? m_clock() : QDateTime::currentDateTimeUtc(); }

    Ft8FoxSettings m_s;
    Clock m_clock;
    Random m_random;
    Continent m_continent;
    Ft8FoxLog* m_log = nullptr;
    std::function<bool(const QString&)> m_simulated;
    Ft8FoxState m_state;
    QList<Heard> m_heard;           // houndcallers.txt's entries
    qint64 m_lastN30 = 0;
    bool m_discardThisCycle = false;
    int m_callersSeen = 0;

    bool m_frozen = false;
    Ft8FoxPlan m_plan;
    Ft8FoxState m_planned;
    QList<Ft8FoxToLog> m_plannedLog;
    QList<std::function<void(Ft8FoxState&)>> m_held;
    struct Removal { QString call; QDateTime due; };
    QList<Removal> m_removals;
};

} // namespace AetherSDR
