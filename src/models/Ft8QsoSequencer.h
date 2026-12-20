// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit: the QSO auto-sequencer. A port of
// the QSO-progress state machine in WSJT-X 3.0.2's widgets/mainwindow.cpp:
//   processMessage        8918-9462   what a double-click (or an auto reply) does
//   auto_sequence         7496-7566   what each decode does while Tx is enabled
//   the CQ: First pick    7018-7031   "Call 1st" (the respond combo's "CQ: First")
//   the other picks       7035-7125   "CQ: Max Dist", "CQ: Max dB", "CQ: Min dB" (7127-7132 is a copy)
//   Wait & Reply / Call   6420-6462   the DX Call button, the right-click pounce on Enable Tx (10096-10102,
//                                     10228-10236), the 8 x / 6.2 x period time-outs (4555-4570)
//   Best S+P              7243-7262   FT4 only (7893 disarms it at the start of an over, 8488 after 120 s)
//   the Tx-start block    8070-8138   73 detection, logging, "disable Tx after 73"
//   Hound (item 15)       decode branch 7385-7428 and hound_reply 14261; the Tx start 7811-7840, 7888-7892; the
//                                     Hound watchdog 8321-8336; clearDX 9831; the doubleClickOnCall2 / processMessage
//                                     guards 8848, 8965, 9017-9021, 9032; DX Call button 10097; elide Tx1 8671
//   the special operating activities (item 14): processMessage 9060-9170, 9250-9272, auto_sequence 7519-7531
//                                     (the exchange received), the Tx-start block 8055-8066 (the exchange sent),
//                                     the Log QSO button 10556-10590 (what is logged), the FT4 "TU; " Tx3 9658-9666
//   set_ntx / txrb / txb  8648-8812   Next / Now selection
//   clearDX, abortQSO, stopTx, auto_tx_mode   9807, 9533, 12290, 3827
//
// PURE: no radio, no audio, no widgets, no timers. It never keys anything. It
// only says what the next over should be, and the caller (the transmit engine)
// decides whether to send it. Every input returns an Ft8SeqUpdate: a snapshot
// of the QSO state plus the events the input caused (enable Tx, disable Tx,
// halt, restart the over in progress, qsoComplete, frequency and parity changes).
//
// The Tx1..Tx6 texts are not made here. The caller supplies a generator (the
// join with Ft8StdMessages' ft8GenStdMsgs); the sequencer calls it where WSJT-X
// calls genStdMsgs, and sends whatever it returned.
//
// Not ported, each with the WSJT-X line it lives at:
//  - Q65 Pileup and SuperFox (excluded: Paul, 2026-12-10), the FOX_OTP verification (it contacts a server)
//  - the Hound lines of genStdMsgs (9785, 9799): they sit behind is77BitMode()'s return and FT8 never reaches them
//  - NCCC Sprint (FT4 with NA VHF and the "NCCC Sprint" setting): the logging after Tx3 and after the
//    exchange is received, the Wait & Reply to RR73 (6417-6450, 9117-9135, 8117, 9196, 9219, 10533)
//  - the "TU; " message queued with a next call (m_bTUmsg, m_nextCall, 9176-9195, 8128-8135, 9442): WSJT-X
//    disables it itself ("### Temporary") and never reaches it. The "TU; " in front of Tx3 that genStdMsgs adds
//    (9658-9666) is ported
//  - JT4, JT9, JT65, Q65, FST4, MSK144 and the fast-mode branches (8925-8932,
//    9195-9226 MSK144/Q65 repeat Tx, 8946-8957 "CQ nnn" QSY, 12860-12876 m_nTx73)
//  - the averaged-message auto reply (7289-7310), so autoReply never becomes true here (the branches that
//    test it are kept); Full Duplex mode (the "!(Full_Duplex && txing)" guards, 3047, 7021, ...)
//  - the MSK144 copies of the Wait and pick blocks (3015-3160), and the Hound / Fox / NCCC Sprint variants
//    of Wait & Reply (6437-6447); "Ignore" is applied from what the caller says about the decode, never
//    looked up here
//  - the dual-Fox "RR73; call1 <call2>" reply of processMessage (9296-9303), which a Hound answers in its own
//    decode branch (7385-7428, ported) and no other mode needs here, and the type-2
//    compound "DE call 73" branch (9339-9355, which is unreachable in WSJT-X:
//    its condition is already part of the preceding branch at 9051-9056)
//  - the Alt-modifier QSY and the MSK144 Tx-first freeze (8880-8890, 8903-8913)
//  - display, alerts, highlighting, lookup(), the EME "OOO" short code
//
// Deliberate differences from WSJT-X:
//  - qsoComplete is emitted at most once per QSO (WSJT-X may prompt to log twice:
//    when it starts sending RR73 and again when the 73 arrives, 8108-8115 and
//    9215-9222). It carries the times and reports captured at that moment; the
//    caller decides whether to prompt, auto-log or ignore it (prompt_to_log and
//    autoLog are the caller's).
//  - "selected" (7024-7028) guards Call 1st for 6 s of wall time; here it guards
//    for the rest of the slot the pick was made in, so a later decode stage of
//    the same slot cannot move the QSO to a second caller.
//  - with an empty DX call, "<dxcall>/R" and "/P" are not appended (8983-8990).
//  - Wait & Reply, pounce, Wait & Call and Best S+P never act on a decode the automation bridge injected
//    (Ft8SeqDecode::simulated): an injected message can never arm Enable Tx from nothing.
//  - Wait & Reply answers only while the operator has armed it with its own button (onReplyButton; RFC #8044,
//    condition 2): never from a typed DX Call, a double-click or "Enable Wait features" alone. The arm is one-shot
//    and lapses after the Tx watchdog's minutes; Enable Tx changing either way, Halt, a new DX Call, a change of mode,
//    My Call, activity or Wait features clear it. WSJT-X answers whenever a DX Call is set and Enable Tx is off.
//  - A pick, Wait & Reply or Wait & Call arms Enable Tx only when processMessage acted on the message; WSJT-X's
//    auto_tx_mode(true) follows processMessage whatever it did.
//  - "CQ: Max Dist" scores the haversine distance between the grid centers (MaidenheadLocator), in km; WSJT-X's
//    azdist_ does the same on 6-character grids padded with blanks. A caller in our own square scores 0 and is never
//    picked (as there); with no grid of ours every caller with a grid scores 1.
//  - `txLog.contains(deCall)` (7041, 7078, 7110) is "the call is in the ADIF log, on any band" (the caller sets
//    Ft8SeqDecode::loggedBefore); WSJT-X reads wsjtx.log, as a substring.
//  - a Tx6 free text is never a "73 message" (8105 type 6 test); only a message
//    with a word that is exactly 73 or RR73 is.

#include "models/Ft8Contest.h"
#include "models/Ft8Respond.h"

#include <QDateTime>
#include <QString>
#include <QStringList>

#include <array>
#include <functional>
#include <optional>

namespace AetherSDR {

// mainwindow.h:763, in WSJT-X's order (comparisons like ">= ROGER_REPORT" are used).
enum class Ft8QsoProgress { Calling, Replying, Report, RogerReport, Rogers, Signoff };

// One decode, as the sequencer needs it (WSJT-X DecodedText).
struct Ft8SeqDecode {
    QString message;            // "CQ K1ABC FN42", "<K1ABC> W1AW -05": jt9's text
    int snr = 0;                // dB
    double dt = 0;              // s (informational)
    int hz = 0;                 // audio offset
    qint64 slotSeconds = 0;     // seconds since UTC midnight at the slot start
    // Does the message pack as a standard one (stdmsg_)? Unset: guessed with
    // Ft8QsoSequencer::guessStandard(); the caller should pass ft8code's answer.
    std::optional<bool> standard;
    bool isTx = false;          // this is our own transmission's line (isTX)
    bool eligible = true;       // false: filtered (WSJT-X's `filtered`), never picked by Call 1st and the others
    // "Ignore" (`ignored`, 2975-3012): IgnoreToday and IgnoreIgnored always, IgnoreB4 only while Enable Tx or
    // pounce is on. Never picked, and never answered by Best S+P; the caller decides them (the log, the list).
    bool ignored = false;
    bool ignoredWorkedBand = false;
    // Filtered by the hide / show-only lists (not by the other filters): 2700-2735, 2855-2890 reset the
    // Max / Min points of a pounce.
    bool listFiltered = false;
    // A list hit with neither Bypass nor "Use filters for Wait and Pounce only": WSJT-X drops the decode right there
    // (mainwindow.cpp:6522, 6551, 6671, 6700 `return`), after the Wait features and before the picks, the auto
    // sequence and both panes (E2E T1 filter comparison, Paul 2026-12-11: as WSJT-X).
    bool listDropped = false;
    // `txLog.contains(deCall)`: the call is already in the log (the pick modes skip it, 7041).
    bool loggedBefore = false;
    // DisplayText's CQPriority for a CQ (or 73) message: the highlight rule that won, as
    // Ft8PocConfig::Highlight::ruleKeys() names it ("callBand", "dxcc"); empty for any other message.
    QString highlightKey;
    // Injected by the automation bridge: it can never arm Enable Tx from nothing (pounce, Wait & Reply,
    // Wait & Call, Best S+P), only be chosen by a QSO that is already armed.
    bool simulated = false;
};

struct Ft8SeqModifiers {
    bool shift = false;
    bool ctrl = false;
    bool alt = false;           // Alt: only put the call in DX Call (8903-8909)
};

// What the six Tx boxes hold. tx[0] is Tx1 ... tx[5] is Tx6.
struct Ft8QsoTxSet {
    std::array<QString, 6> tx;
    bool tx1Enabled = true;     // ui->tx1->isEnabled(): false when Tx1 is elided (8666-8675)
    bool keepTx5 = false;       // the generator left Tx5 alone: keep the current text
};

// genStdMsgs' inputs besides My Call / My Grid (which the generator owns).
struct Ft8QsoGenInput {
    QString dxCall;             // empty: Tx1-Tx4 are blank
    QString dxGrid;
    int report = 0;             // dB to send (rptSpinBox)
    bool sendRR73 = false;
    bool unconditional = false; // rewrite Tx5 even if the call is unchanged
    bool tuMessage = false;     // FT4 FT Roundup, a double-click right after RR73: "TU; " in front of Tx3
};

struct Ft8SeqSettings {
    QString myCall;                 // the operator's own call; empty: nothing is sequenced
    bool ft4 = false;               // FT4: 7.5 s slots, RR73 always
    bool autoSeq = false;           // "Auto Seq" (cbAutoSeq)
    // The respond combo. `call1st` is the same setting seen as WSJT-X's "Call 1st": setSettings() keeps the two
    // in step (call1st alone means First; otherwise call1st follows respond).
    Ft8Respond respond = Ft8Respond::None;
    bool call1st = false;
    bool waitFeatures = true;       // "Enable Wait features" (WaitFeaturesEnabled)
    int replyWaitMinutes = 6;       // how long a Reply arm waits: the Tx watchdog's minutes (6 when it is off)
    QString myGrid;                 // for "CQ: Max Dist"; empty or invalid: every distance counts 1
    bool forceCall1st = false;      // "Calling CQ forces Call 1st" (8542)
    bool holdTxFreq = false;        // "Hold Tx Freq"
    bool disableTxOn73 = true;      // "Disable Tx after sending 73" (73TxDisable)
    bool quickCall = true;          // "Double-click on call sets Tx enable" (QuickCall)
    bool sendRR73 = false;          // Tx4 is RR73 instead of RRR (m_send_RR73)
    bool clearDxGrid = false;       // clearDX also clears DX Grid (clear_DXgrid)
    Ft8SpecOp specOp = Ft8SpecOp::None;   // the special operating activity (item 14)
    bool zz00 = false;              // Logging's "Fill missing grids with ZZ00": it fills the exchange grid too
};

// Hound (item 15): what the Hound picks up from the Fox's own words (7385-7428). The Fox frequency is the audio
// offset the report came in on; the Tx3 over after the first is sent 300 Hz away from it (7831-7836).

// What the operator would log. Times are UTC.
struct Ft8QsoComplete {
    QString dxCall;
    QString dxGrid;
    QString rptSent;                // "-05", as in our message ("R-05" gives "-05")
    QString rptRcvd;
    QDateTime on;
    QDateTime off;
    int txFreq = 0;                 // audio offset
    // The exchange as the Log QSO button works it out (10556-10590): sent and received, empty outside an
    // activity. With an activity, rptSent / rptRcvd and dxGrid follow it (EU VHF takes the grid from it).
    QString xSent;
    QString xRcvd;
};

struct Ft8SeqUpdate {
    // The state after the input.
    Ft8QsoProgress progress = Ft8QsoProgress::Calling;
    int ntx = 6;                    // the Tx message to send next, 1..6
    QString txMessage;              // its text (empty: nothing to send)
    QString dxCall;
    QString dxGrid;
    int report = 0;                 // dB we will send
    QString rptRcvd;
    bool txEnabled = false;         // "Enable Tx" as the sequencer believes it

    // What the input caused.
    bool processed = false;         // a decode was acted on (state may have changed)
    bool enableTx = false;          // turn Enable Tx on (quick call)
    bool disableTx = false;         // turn Enable Tx off (after 73, Halt)
    bool houndWatchdog = false;     // Hound: five minutes since Enable Tx was last turned on (8332): Tx is off
    bool haltTx = false;            // stop the over in progress now
    QString haltReason;             // why, when the sequencer itself stops it (shown as the stop's status)
    bool restartTx = false;         // an over is in progress: restart it with txMessage
    bool messagesChanged = false;   // the Tx1..Tx6 texts were regenerated
    bool autoSeqForcedOn = false;   // "Calling CQ forces Call 1st" turned Auto Seq and Call 1st on
    // The Wait and pick state after the input, for the buttons.
    bool pounce = false;            // pounce is on (right-click on Enable Tx)
    bool waitCall = false;          // Wait & Call is on (the DX Call button)
    bool bestSp = false;            // Best S+P is armed (FT4)
    bool reply = false;             // Wait & Reply is armed (the Reply button)
    bool replyArmable = false;      // the Reply button may be pressed now (Enable Tx off, a DX Call, Wait features)
    std::optional<bool> txFirst;    // set "Tx even/1st" (true: transmit in the first half of the minute)
    std::optional<int> txFreq;      // new Tx audio offset
    std::optional<int> rxFreq;      // new Rx audio offset
    std::optional<Ft8QsoComplete> qsoComplete;
    // A decode that looks like another activity than the selected one (9065-9074, 9087-9095): WSJT-X shows a
    // message box "Should you switch to ... mode?"; here the text, for the caller to show.
    QString activityHint;
};

class Ft8QsoSequencer {
public:
    using Generator = std::function<Ft8QsoTxSet(const Ft8QsoGenInput&)>;
    using Clock = std::function<QDateTime()>;

    Ft8QsoSequencer();

    void setSettings(const Ft8SeqSettings& settings);
    const Ft8SeqSettings& settings() const { return m_s; }
    // Called where WSJT-X calls genStdMsgs. Without one, no message is ever produced.
    void setGenerator(Generator generator) { m_generator = std::move(generator); }
    void setClock(Clock clock) { m_clock = std::move(clock); }

    // State the operator sets (the matching WSJT-X widgets).
    void setDxCall(const QString& call);
    void setDxGrid(const QString& grid) { m_dxGrid = grid.trimmed().toUpper(); }
    void setReport(int db) { m_report = qBound(-50, db, 49); }
    void setTxFreq(int hz) { m_txFreq = hz; }
    void setRxFreq(int hz) { m_rxFreq = hz; }
    void setTxText(int n, const QString& text);    // the operator edited a Tx box
    // The caller tells us whether an over is in progress (m_transmitting) and
    // whether Enable Tx is on, when it changes them itself (the button, the watchdog).
    void setTransmitting(bool on) { m_transmitting = on; }
    void setTxEnabled(bool on);

    // Inputs. Each returns the state and the events it caused.
    Ft8SeqUpdate onDoubleClick(const Ft8SeqDecode& decode, Ft8SeqModifiers mod = {});
    // A UDP Reply message (13320-13334): like a double-click, but only a CQ / 73 /
    // Hold-Tx-Freq message counts as one.
    Ft8SeqUpdate onUdpReply(const Ft8SeqDecode& decode, Ft8SeqModifiers mod = {});
    // Every decode, while the app is running (auto_sequence, Call 1st, report capture).
    Ft8SeqUpdate onDecode(const Ft8SeqDecode& decode);
    // A Tx radio button (now = false: "Next") or a Tx button ("Now"): txrbN / txbN.
    Ft8SeqUpdate onSelectTx(int n, bool now);
    Ft8SeqUpdate onEnableTx(bool on);              // the Enable Tx button (auto_tx_mode)
    Ft8SeqUpdate onTxStarted();                    // an over begins (or is restarted)
    Ft8SeqUpdate onTxFinished();                   // an over ended
    Ft8SeqUpdate onHalt();                         // Halt Tx
    // The DX Call button (on_DX_Call_Button_clicked, 10096): Wait & Call goes on only with Auto Seq, a DX Call
    // and FT8 / FT4; otherwise it is refused (waitCall false in the update).
    Ft8SeqUpdate onDxCallButton(bool checked);
    // A right-click on the DX Call button (10161): DX Call, DX Grid and Tx5 are cleared and the points reset.
    Ft8SeqUpdate onDxCallButtonRightClick();
    // A right-click on Enable Tx (10228): pounce on or off. Needs a respond pick and Wait features; it never
    // arms by itself, only a CQ picked afterwards does.
    Ft8SeqUpdate onPounceToggle();
    Ft8SeqUpdate onBestSp();                       // the Best S+P button / Alt+B (15332); FT4 only
    // The Reply button (ours; RFC #8044 condition 2): arm Wait & Reply, or clear the arm. Arming needs Enable Tx off,
    // Wait features, My Call and a DX Call (a Hound answers its Fox without one); otherwise it is refused (reply
    // false in the update). The arm answers one message, and lapses after replyWaitMinutes.
    Ft8SeqUpdate onReplyButton(bool armed);
    bool replyArmed() const { return m_replyArmed; }
    // The clock: the Wait & Reply / Wait & Call time-outs, the 3 s pounce window after a pick, Best S+P's 120 s.
    Ft8SeqUpdate onTick();
    // The state as the buttons show it, with no event.
    Ft8SeqUpdate state() const { return snapshot(Ft8SeqUpdate{}); }
    // Tune is on (m_tune): hound_reply does nothing then (14262).
    void setTuning(bool on) { m_tuning = on; }
    // The random Tx offset a Hound picks (QRandomGenerator::bounded(1000, 2999), 7823-7826): [lo, hi). A test
    // supplies its own.
    void setRandom(std::function<int(int, int)> random) { m_random = std::move(random); }
    // The Hound watchdog (8321-8336): Tx must be re-enabled at least every five minutes while it calls the Fox
    // (Tx1). Minutes left when it is down to two or one (the label's "HWD:2m" and "HWD:1m"); -1 otherwise.
    int houndWatchdogMinutes() const;
    int foxFreq() const { return m_nFoxFreq; }
    // The Log QSO dialog is opened (10596-10616): the points reset, the Wait time-outs stop.
    Ft8SeqUpdate onLogQsoOpened();
    Ft8SeqUpdate onGenerateStdMsgs();              // "Generate Std Msgs"
    Ft8SeqUpdate onClearDx();                      // F4
    Ft8SeqUpdate onAbortQso();                     // Esc
    Ft8SeqUpdate regenerate(bool unconditional = false);

    // The QSO as the Log QSO button would log it (on_logQSOButton_clicked, 10545-10590): the times
    // default as emitQsoComplete does. Nothing is marked logged.
    Ft8QsoComplete currentQso() const;
    // acceptQSO's "m_dateTimeQSOOn = QDateTime {}" (mainwindow.cpp:10683) and its "m_xSent.clear (); m_xRcvd.clear ()"
    // (10697-10698).
    void clearQsoStart() { m_qsoOn = QDateTime(); }
    void clearExchange() { m_xSent.clear(); m_xRcvd.clear(); }
    const QString& xSent() const { return m_xSent; }
    const QString& xRcvd() const { return m_xRcvd; }

    // State.
    Ft8QsoProgress progress() const { return m_progress; }
    int ntx() const { return m_ntx; }
    QString txMessage() const;
    const Ft8QsoTxSet& txSet() const { return m_tx; }
    const QString& dxCall() const { return m_dxCall; }
    const QString& dxGrid() const { return m_dxGrid; }
    int report() const { return m_report; }
    const QString& rptRcvd() const { return m_rptRcvd; }
    const QString& rptSent() const { return m_rptSent; }
    bool txEnabled() const { return m_txEnabled; }
    bool callingCq() const { return m_callingCq; }
    bool pounce() const { return pounceActive(); }
    bool waitCall() const { return m_waitCall; }
    bool bestSp() const { return m_bestSpArmed; }
    // The pick scores (maxDPoints, maxdBPoints, mindBPoints).
    int maxDistPoints() const { return m_maxDist; }
    int maxDbPoints() const { return m_maxDb; }
    int minDbPoints() const { return m_minDb; }
    bool txFirst() const { return m_txFirst; }
    int txFreq() const { return m_txFreq; }
    int rxFreq() const { return m_rxFreq; }
    double trPeriod() const { return m_s.ft4 ? 7.5 : 15.0; }

    // Pure helpers, also used by the tests.
    static bool guessStandard(const QString& message);
    static QString baseCallsign(const QString& call);          // Radio::base_callsign
    static bool isCallsign(const QString& call);               // Radio::is_callsign
    static bool is73Message(const QString& message);           // message_is_73, 315-321

private:
    struct Parsed;
    Parsed parse(const Ft8SeqDecode& d) const;
    bool processMessage(const Ft8SeqDecode& d, Ft8SeqModifiers mod, bool doubleClicked,
                        Ft8SeqUpdate& u);
    void autoSequence(const Ft8SeqDecode& d, int startTol, int stopTol, Ft8SeqUpdate& u);
    void captureReport(const Parsed& p);
    void setNtx(int n);                    // m_ntx = n, plus the radio button's toggled() effects
    // Replying (we call them) and Report (we answer their call) start a QSO: its completion is reported afresh.
    // Without this only a session's first QSO was ever reported (no prompt, no auto log, no UDP log) unless the DX
    // Call was cleared between QSOs (Paul's FT4 QSOs after an FT8 one, 2026-12-19).
    void setProgress(Ft8QsoProgress p)
    {
        if (p == Ft8QsoProgress::Replying || p == Ft8QsoProgress::Report) m_qsoLogged = false;
        m_progress = p;
    }
    void setDateTimeQso(int n);            // set_dateTimeQSO, 8627-8647
    void setTxEnabledInternal(bool on, Ft8SeqUpdate& u);    // auto_tx_mode(on): on_autoButton_clicked
    void resetPoints();
    bool pounceActive() const;
    void stopWaitTimers();
    bool replyArmable() const;
    void disarmReply();
    void waitFeaturesFor(const Ft8SeqDecode& d, const Parsed& p, Ft8SeqUpdate& u);
    void houndDecode(const Ft8SeqDecode& d, const Parsed& p, Ft8SeqUpdate& u);
    void houndReply(const Ft8SeqDecode& d, int report, Ft8SeqUpdate& u);
    void houndTxFreq(Ft8SeqUpdate& u);
    bool houndWrongSlot(const Ft8SeqDecode& d) const;
    int effectiveNtx() const;
    void pickRespond(const Ft8SeqDecode& d, const Parsed& p, Ft8SeqUpdate& u);
    void applyPick(const Ft8SeqDecode& d, const Parsed& p, bool viaPounce, bool first, Ft8SeqUpdate& u);
    void bestSpFor(const Ft8SeqDecode& d, const Parsed& p, Ft8SeqUpdate& u);
    void markQsoStart();
    void halt(Ft8SeqUpdate& u);
    void clearDx();
    void emitQsoComplete(Ft8SeqUpdate& u);
    void setTxFreqOut(int hz, Ft8SeqUpdate& u);
    void setRxFreqOut(int hz, Ft8SeqUpdate& u);
    Ft8SeqUpdate snapshot(Ft8SeqUpdate u) const;
    QDateTime now() const { return m_clock ? m_clock() : QDateTime::currentDateTimeUtc(); }
    QString baseCall() const { return baseCallsign(m_s.myCall); }

    Ft8SeqSettings m_s;
    Generator m_generator;
    Clock m_clock;
    Ft8QsoTxSet m_tx;

    int m_ntx = 6;
    Ft8QsoProgress m_progress = Ft8QsoProgress::Calling;
    QString m_dxCall;
    QString m_dxGrid;
    QString m_rptSent;
    QString m_rptRcvd;
    int m_report = 0;
    bool m_txFirst = false;
    int m_txFreq = 1500;
    int m_rxFreq = 1500;
    bool m_txEnabled = false;       // m_auto
    bool m_transmitting = false;
    bool m_callingCq = false;       // m_bCallingCQ
    bool m_autoReply = false;       // m_bAutoReply (never set: averaging is not ported)
    bool m_sentFirst73 = false;
    QString m_currentMessage;       // the over most recently started
    QString m_lastMessage;          // the one before it
    QDateTime m_qsoOn;              // m_dateTimeQSOOn; invalid when unset
    QString m_xSent;                // the contest exchange sent / received so far (m_xSent, m_xRcvd)
    QString m_xRcvd;
    QDateTime m_sentTx3;            // FT4: when an over last began (m_dateTimeSentTx3, 12673), and when RR73 came in
    QDateTime m_rcvdRr73;           // (m_dateTimeRcvdRR73, 9176); invalid: never
    bool m_doubleClicking = false;  // processMessage is acting on a double-click (m_bDoubleClicked)
    bool m_qsoLogged = false;       // qsoComplete already emitted for this QSO (cleared as the next one starts)
    qint64 m_selectedSlot = -1;     // the slot a Call 1st pick was made in

    // Wait & Reply / Wait & Call / pounce (mainwindow.cpp:249-250, 263-268; the timers are deadlines on the clock).
    bool m_pounce = false;
    QDateTime m_pounceEnds;         // set when a pick arms Enable Tx: pounce drops 3 s later (3789); 2 s after a log (10608)
    bool m_waitCall = false;        // wait_and_call (the DX Call button)
    bool m_noWaitAndCall = false;
    // Wait & Reply answers only while the Reply button's arm is in force (RFC #8044 condition 2). WSJT-X answers
    // whenever a DX Call is set and Enable Tx is off, after Halt and the watchdog too. (A deliberate difference.)
    bool m_replyArmed = false;
    QDateTime m_replyArmEnds;       // when the arm lapses unused
    // Hound
    bool m_tuning = false;
    int m_nFoxFreq = 0;             // the audio offset the Fox's report came in on (m_nFoxFreq)
    int m_nSentFoxRrpt = 0;         // 1: the next Tx3 is the first (on the Fox's frequency); 2: later ones move off it
    QDateTime m_autoOn;             // m_tAutoOn: the last time Enable Tx was clicked, on or off
    std::function<int(int, int)> m_random;
    QDateTime m_replyEnds;          // stopWRTimer
    QDateTime m_callEnds;           // stopWCTimer
    int m_maxDist = 0;              // maxDPoints
    int m_maxDb = -28;              // maxdBPoints
    int m_minDb = 99;               // mindBPoints
    // Best S+P
    bool m_bestSpArmed = false;
    QDateTime m_bestSpStart;
    QString m_bestPriority;         // m_BestCQpriority
    qint64 m_bestSlot = -1;
};

} // namespace AetherSDR
