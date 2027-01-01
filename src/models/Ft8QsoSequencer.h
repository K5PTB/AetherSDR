// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, transmit: the QSO sequencer. It is told what was decoded and what the operator did, and answers
// with the message to send next and what to do about Enable Tx. A port of the QSO state machine in WSJT-X 3.0.2's
// widgets/mainwindow.cpp, whose line numbers the code gives:
//   processMessage        8918-9462   what a double-click (or an auto reply) does
//   auto_sequence         7496-7566   what each decode does while Tx is enabled
//   the respond picks     7018-7125   "CQ: First", "CQ: Max Dist", "CQ: Max dB", "CQ: Min dB"
//   Wait & Reply / Call   6420-6462   and pounce (10096-10102, 10228-10236), the time-outs (4555-4570)
//   Best S+P              7243-7262   as the pick "CQ: New Ones", armed by pounce, in FT8 too
//   the Tx-start block    8070-8138   73 detection, logging, "disable Tx after 73"
//   set_ntx, txrb, txb    8648-8812   the Tx1 to Tx6 choice, "Next" and "Now"
//   clearDX, abortQSO, stopTx, auto_tx_mode   9807, 9533, 12290, 3827
//
// Pure: it owns no radio, no timer and no widget, and it never keys. The caller feeds it decodes and the operator's
// actions, calls onTick() for the clock, and acts on the Ft8SeqUpdate it gets back.
//
// The Tx1 to Tx6 texts come from a generator the caller supplies (Ft8QsoGen); it is called where WSJT-X calls
// genStdMsgs.
//
// The Hound of FT8's DXpedition mode is here (7385-7428, hound_reply 14261, 7811-7840, 8321-8336). Not ported: the Fox,
// SuperFox, the modes other than FT8 and FT4, Q65 Pileup, Full Duplex, the
// averaged-message auto reply (7289-7310), the NCCC Sprint's sequence (9117-9135), the disabled "TU;" queue (9176-9195)
// and WSJT-X's lookup and display side effects.
//
// Deliberate differences from WSJT-X:
//  - A decode turns Enable Tx on only while the operator has armed Reply, Wait & Call or pounce
//    (RFC #8044, condition 2), and only if the message was acted on. WSJT-X's Wait & Reply answers whenever a DX Call
//    is set and Enable Tx is off, after Halt and the watchdog too.
//  - Halt, Enable Tx going off, a change of mode or My Call, and Wait features going off clear all three. WSJT-X's
//    Halt leaves Best S+P armed.
//  - The Reply arm answers one message, for the station in DX Call when it was set; it lapses after the Tx watchdog's
//    minutes.
//  - qsoComplete is reported once per QSO. WSJT-X can prompt twice, when RR73 goes out and when the 73 comes in
//    (8108-8115, 9215-9222).
//  - "selected" (7024-7028) guards CQ: First for 6 s; here it is the rest of the slot, so that a later decoding pass
//    can't move the QSO to a second caller.
//  - With an empty DX Call, "<dxcall>/R" and "/P" are not appended (8983-8990).
//  - "CQ: Max Dist" scores the distance between the grid centers in km. A caller in our own square scores 0 and is
//    not picked, as in WSJT-X.
//  - "In the log" (7041, 7078, 7110) is the call in the ADIF log on any band; WSJT-X looks for it anywhere in
//    wsjtx.log.
//  - A contest exchange belongs to one station: it is forgotten when DX Call becomes another. WSJT-X keeps it until a QSO
//    is logged, and so can log the exchange of the station before. Only the station being worked sets the exchange
//    received (in WSJT-X any EU VHF caller does, 7528), and the exchange sent is read from the message that went out.
//  - An exchange after "TU; " is read like any other; WSJT-X misses its R and sends the exchange again.
//  - A contest's exchange in another activity shows a hint, not a message box (9065-9088).
//  - A Hound answers its Fox only while Enable Tx is on or Reply is armed (hound_reply turns it on regardless), and only
//    the station in DX Call is its Fox. It logs on the Fox's RR73 after it has sent its R and report, not on any RR73.
//  - A free text is a "73 message" only with a word that is exactly 73 or RR73.
//  - A decode that is not off the air now (`simulated`: a saved file) never turns Enable Tx on, not even double-clicked.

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
    bool isTx = false;          // this is our own transmission's line (isTX)
    bool eligible = true;       // false: filtered (WSJT-X's `filtered`), never picked by Call 1st and the others
    // "Ignore" (`ignored`, 2975-3012): IgnoreToday and IgnoreIgnored always, IgnoreB4 only while Enable Tx or
    // pounce is on. Never picked; the caller decides them (the log, the list).
    bool ignored = false;
    bool ignoredWorkedBand = false;
    // Filtered by the hide / show-only lists (not by the other filters): 2700-2735, 2855-2890 reset the
    // Max / Min points of a pounce.
    bool listFiltered = false;
    // A list hit with neither Bypass nor "Use filters for Wait and Pounce only": WSJT-X drops the decode right there
    // (6522, 6551, 6671, 6700), after the Wait features and before the picks and the auto sequence.
    bool listDropped = false;
    // `txLog.contains(deCall)`: the call is already in the log (the pick modes skip it, 7041).
    bool loggedBefore = false;
    // DisplayText's CQPriority for a CQ (or 73) message: the highlight rule that won, as
    // Ft8ToolConfig::Highlight::ruleKeys() names it ("callBand", "dxcc"); empty for any other message.
    QString highlightKey;
    // Not off the air (a replayed file, the automation bridge): it can never turn Enable Tx on, only be chosen
    // while Enable Tx is on already.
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
    bool tuMessage = false;     // "TU; " before Tx3 (FT Roundup in FT4)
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
    Ft8SpecOp contest = Ft8SpecOp::None;
    bool hound = false;             // FT8 DXpedition mode, calling the Fox
    bool zz00 = false;              // "Fill missing grids with ZZ00", for the exchange of a grid contest
};

// What the operator would log. Times are UTC.
struct Ft8QsoComplete {
    QString dxCall;
    QString dxGrid;
    QString rptSent;                // "-05", as in our message ("R-05" gives "-05")
    QString rptRcvd;
    QDateTime on;
    QDateTime off;
    int txFreq = 0;                 // audio offset
    QString xSent;                  // the contest exchanges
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
    bool haltTx = false;            // stop the over in progress now
    QString hint;                   // something to tell the operator (a contest exchange came, and no contest is on)
    QString haltReason;             // why, when the sequencer itself stops it (shown as the stop's status)
    bool restartTx = false;         // an over is in progress: restart it with txMessage
    bool messagesChanged = false;   // the Tx1..Tx6 texts were regenerated
    bool autoSeqForcedOn = false;   // "Calling CQ forces Call 1st" turned Auto Seq and Call 1st on
    // The Wait and pick state after the input, for the buttons.
    bool pounce = false;            // pounce is on (right-click on Enable Tx)
    bool waitCall = false;          // Wait & Call is on (the DX Call button)
    bool reply = false;             // Wait & Reply is armed (the Reply button)
    bool replyArmable = false;      // the Reply button may be pressed now (Enable Tx off, a DX Call, Wait features)
    std::optional<bool> txFirst;    // set "Tx even/1st" (true: transmit in the first half of the minute)
    std::optional<int> txFreq;      // new Tx audio offset
    std::optional<int> rxFreq;      // new Rx audio offset
    std::optional<Ft8QsoComplete> qsoComplete;
    bool houndExpired = false;      // a Hound called for five minutes: Enable Tx went off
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
    // whether Enable Tx is on, when it changes them itself (the button, the watchdog). Off clears every arm.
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
    // The DX Call button (on_DX_Call_Button_clicked, 10096): Wait & Call goes on only with Auto Seq and a DX Call;
    // otherwise it is refused (waitCall false in the update).
    Ft8SeqUpdate onDxCallButton(bool checked);
    // A right-click on the DX Call button (10161): DX Call, DX Grid and Tx5 are cleared and the points reset.
    Ft8SeqUpdate onDxCallButtonRightClick();
    // A Hound calls for five minutes after Enable Tx; the minutes left when they are two or fewer, else -1 (8321-8336).
    int houndMinutesLeft() const;
    // A right-click on Enable Tx (10228): pounce on or off. Needs a respond pick and Wait features; it never
    // arms by itself, only a CQ picked afterwards does.
    Ft8SeqUpdate onPounceToggle();
    // The Reply button (ours; RFC #8044 condition 2): arm Wait & Reply, or clear the arm. Arming needs Enable Tx off,
    // Wait features, My Call and a DX Call; otherwise it is refused (reply false in the update). The arm answers one
    // message, and lapses after replyWaitMinutes.
    Ft8SeqUpdate onReplyButton(bool armed);
    bool replyArmed() const { return m_replyArmed; }
    // Transmit can't be used any more (a disconnect, no slice, the window closing): every arm is cleared.
    Ft8SeqUpdate onTransmitUnavailable();
    bool anyArmed() const { return m_replyArmed || m_waitCall || m_pounce; }
    // The clock: the Wait & Reply / Wait & Call time-outs, the 3 s pounce window after a pick.
    Ft8SeqUpdate onTick();
    // The state as the buttons show it, with no event.
    Ft8SeqUpdate state() const { return snapshot(Ft8SeqUpdate{}); }
    // The Log QSO dialog is opened (10596-10616): the points reset, the Wait time-outs stop.
    Ft8SeqUpdate onLogQsoOpened();
    Ft8SeqUpdate onGenerateStdMsgs();              // "Generate Std Msgs"
    Ft8SeqUpdate onClearDx();                      // F4
    Ft8SeqUpdate onAbortQso();                     // Esc
    Ft8SeqUpdate regenerate(bool unconditional = false, bool doubleClicked = false);

    // The QSO as the Log QSO button would log it (on_logQSOButton_clicked, 10545-10590): the times
    // default as emitQsoComplete does. Nothing is marked logged.
    Ft8QsoComplete currentQso() const;
    // The QSO was logged (acceptQSO, 10683-10697): its start and its exchanges are done with.
    void clearQsoStart()
    {
        m_qsoOn = QDateTime();
        clearExchange();
    }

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
    // The pick scores (maxDPoints, maxdBPoints, mindBPoints).
    int maxDistPoints() const { return m_maxDist; }
    int maxDbPoints() const { return m_maxDb; }
    int minDbPoints() const { return m_minDb; }
    bool txFirst() const { return m_txFirst; }
    int txFreq() const { return m_txFreq; }
    int rxFreq() const { return m_rxFreq; }
    double trPeriod() const { return m_s.ft4 ? 7.5 : 15.0; }

    // Pure helpers, also used by the tests.
    static bool isStandard(const QString& message);            // stdmsg_: packs as something other than free text
    static bool isCallsign(const QString& call);               // Radio::is_callsign
    static bool is73Message(const QString& message);           // message_is_73, 315-321
    // The exchange at the end of a message, "579 NJ", "6A SNJ" or "570123 JO65AB" (9054-9080), and the contest that
    // sends it (None: there is none). `roger`: an R stands before it.
    struct Exchange {
        Ft8SpecOp contest = Ft8SpecOp::None;
        bool roger = false;
        QString text;
    };
    static Exchange exchangeOf(const QString& message);

private:
    struct Parsed;
    Parsed parse(const Ft8SeqDecode& d) const;
    bool processMessage(const Ft8SeqDecode& d, Ft8SeqModifiers mod, bool doubleClicked,
                        Ft8SeqUpdate& u);
    void autoSequence(const Ft8SeqDecode& d, int startTol, int stopTol, Ft8SeqUpdate& u);
    void captureReport(const Parsed& p);
    void houndDecode(const Ft8SeqDecode& d, Ft8SeqUpdate& u);
    void houndTxFreq(Ft8SeqUpdate& u);
    int messageNumber() const { return m_s.hound && m_ntx != 3 ? 1 : m_ntx; }   // a Hound sends Tx1 or Tx3 (7888)
    void clearExchange()
    {
        m_xSent.clear();
        m_xRcvd.clear();
    }
    void setNtx(int n);                    // m_ntx = n, plus the radio button's toggled() effects
    // Replying (we call them) and Report (we answer their call) start a QSO: its completion is reported afresh.
    // Without this only a session's first QSO was ever reported (no prompt, no auto log, no UDP log) unless the DX
    // Call was cleared between QSOs.
    void setProgress(Ft8QsoProgress p)
    {
        // So does a caller who opens with a report, skipping the grid: from Calling straight to RogerReport.
        if (p == Ft8QsoProgress::Replying || p == Ft8QsoProgress::Report
            || (p == Ft8QsoProgress::RogerReport && m_progress == Ft8QsoProgress::Calling))
            m_qsoLogged = false;
        m_progress = p;
    }
    void setDateTimeQso(int n);            // set_dateTimeQSO, 8627-8647
    void setTxEnabledInternal(bool on, Ft8SeqUpdate& u);    // auto_tx_mode(on): on_autoButton_clicked
    void resetPoints();
    bool pounceActive() const;
    void stopWaitTimers();
    bool replyArmable() const;
    void disarmReply();
    void disarmAll();
    void changeDxCall(const QString& call);
    void waitFeaturesFor(const Ft8SeqDecode& d, const Parsed& p, Ft8SeqUpdate& u);
    void pickRespond(const Ft8SeqDecode& d, const Parsed& p, Ft8SeqUpdate& u);
    void applyPick(const Ft8SeqDecode& d, const Parsed& p, bool viaPounce, bool first, Ft8SeqUpdate& u);
    void markQsoStart();
    void halt(Ft8SeqUpdate& u);
    void clearDx();
    void emitQsoComplete(Ft8SeqUpdate& u);
    void setTxFreqOut(int hz, Ft8SeqUpdate& u);
    void setRxFreqOut(int hz, Ft8SeqUpdate& u);
    Ft8SeqUpdate snapshot(Ft8SeqUpdate u) const;
    QDateTime now() const { return m_clock ? m_clock() : QDateTime::currentDateTimeUtc(); }
    QString baseCall() const;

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
    QString m_xSent;                // the exchange sent to and received from the station in DX Call (m_xSent, m_xRcvd)
    QString m_xRcvd;
    QDateTime m_ft4OverAt;          // the last FT4 over (m_dateTimeSentTx3), and the last RR73 to me (m_dateTimeRcvdRR73)
    QDateTime m_ft4Rr73At;
    int m_report = 0;
    bool m_txFirst = false;
    int m_txFreq = 1500;
    int m_rxFreq = 1500;
    bool m_txEnabled = false;       // m_auto
    bool m_transmitting = false;
    bool m_callingCq = false;       // m_bCallingCQ
    bool m_sentFirst73 = false;
    QString m_currentMessage;       // the over most recently started
    QString m_lastMessage;          // the one before it
    QDateTime m_qsoOn;              // m_dateTimeQSOOn; invalid when unset
    bool m_qsoLogged = false;       // qsoComplete already emitted for this QSO (cleared as the next one starts)
    qint64 m_selectedSlot = -1;     // the slot a Call 1st pick was made in

    // Wait & Reply / Wait & Call / pounce (mainwindow.cpp:249-250, 263-268; the timers are deadlines on the clock).
    bool m_pounce = false;
    QDateTime m_pounceEnds;         // set when a pick arms Enable Tx: pounce drops 3 s later (3789); 2 s after a log (10608)
    bool m_waitCall = false;        // wait_and_call (the DX Call button)
    bool m_noWaitAndCall = false;
    bool m_replyArmed = false;
    QDateTime m_replyArmEnds;       // when the arm lapses unused
    QDateTime m_replyEnds;          // stopWRTimer
    QDateTime m_callEnds;           // stopWCTimer
    int m_maxDist = 0;              // maxDPoints
    int m_maxDb = -28;              // maxdBPoints
    int m_newRank = 0;              // CQ: New Ones: 1 a new call on the band, 2 a new DXCC
    int m_minDb = 99;               // mindBPoints
    // Hound
    QDateTime m_enabledAt;          // Enable Tx last went on (m_tAutoOn)
    int m_foxHz = 0;                // where the Fox called us (m_nFoxFreq)
    int m_tx3Sent = 0;              // overs with Tx3 since (m_nSentFoxRrpt)
};

} // namespace AetherSDR
