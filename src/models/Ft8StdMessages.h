// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit: the standard messages Tx1..Tx6
// for a QSO, WSJT-X 3.0.2's MainWindow::genStdMsgs and genCQMsg
// (widgets/mainwindow.cpp:9564-9783, 9466-9527), FT8 / FT4 only (77-bit modes), with the special operating
// activities of item 14 (NA VHF, EU VHF, Field Day, FT Roundup, WW Digi, ARRL Digi: 9636-9668, 9505-9526).
// Pure: no Qt objects beyond QString, no state.
//
// Tx1 reply with grid        Tx2 report        Tx3 R+report
// Tx4 RR73 (or RRR)          Tx5 73            Tx6 CQ
//
// The strings are exactly what WSJT-X puts in its Tx boxes (upper case, and a
// trailing space where WSJT-X leaves one, e.g. Tx1 with an empty grid). The
// encoder normalises whitespace before packing.
//
// Not carried over:
//  - the "type 2 compound callsign" choices (Settings > General). genStdMsgs
//    returns at line 9723 for 77-bit modes before reaching them: FT8 and FT4
//    send compound / non-standard calls as type 4 messages with <hashed>
//    calls instead. They apply to JT65 / JT9 only.
//  - Fox / Hound (item 15), Q65 Pileup and the Hound's Tx1 rules.
//
// One deliberate difference: with an empty My Call every message is empty.
// WSJT-X would generate text with a blank callsign; nothing here may be sent
// without an operator callsign (TX-DESIGN safety).

#include "models/Ft8Contest.h"

#include <QString>

#include <array>

namespace AetherSDR {

struct Ft8StdMsgInput {
    QString myCall;                 // the operator's own call, never the radio's
    QString myGrid;                 // 4 characters are used
    QString dxCall;                 // empty: only Tx6 (CQ) is generated
    int report = 0;                 // dB, the SNR of the DX's last decode
    bool sendRR73 = false;          // Tx4 RR73 instead of RRR (m_send_RR73)
    QString cqType = QStringLiteral("CQ");  // "CQ", "CQ DX", "CQ POTA", ...
    // Tx5 (73) is rewritten only when forced, when the DX call's base call
    // changes, or when there was none (lines 9712-9720).
    bool unconditional = false;
    QString lastCallsign;           // base call Tx5 was last generated for
    // The special operating activity (item 14). `myGrid` is the full grid then (EU VHF sends 6 characters).
    Ft8SpecOp specOp = Ft8SpecOp::None;
    QString fieldDayExchange;       // Field_Day_Exchange: "6A SNJ"
    QString rttyExchange;           // RTTY_Exchange: "NJ", "DX", "#"
    int serial = 1;                 // sbSerialNumber: EU VHF, and FT Roundup with "DX" or "#"
    QString contestName;            // Contest_Name, used after CQ when individualContestName
    bool individualContestName = false;
    // FT4 FT Roundup: "TU; " goes in front of Tx3 (9657-9666). The sequencer decides: it knows the times.
    bool tuMessage = false;
};

struct Ft8StdMsgs {
    // tx[0] is Tx1 ... tx[5] is Tx6. Empty strings are "no message".
    std::array<QString, 6> tx;
    bool tx5Updated = false;        // false: keep the current Tx5 text (or, when
                                    // unconditional with no DX call, clear it)
    QString lastCallsign;           // carry into the next call's lastCallsign
    bool isCq = false;              // no DX call: Tx6 is the message to send
};

// Radio::base_callsign (Radio.cpp:155): the larger side of the first '/',
// upper case; the right side wins a tie.
QString ft8BaseCallsign(const QString& call);

// MainWindow::stdCall (mainwindow.cpp:9540): a call that packs as a standard
// callsign (optional /R or /P).
bool ft8IsStdCall(const QString& call);

// The CQ modifier from the Tx6 text, as on_tx6_editingFinished derives it
// (mainwindow.cpp:10073-10085): the second word when it is 1-4 letters or 1-3
// digits, else plain "CQ".
QString ft8CqTypeFromText(const QString& tx6Text);

// "%+2.2d": -12, +05, -05, +00.
QString ft8FormatReport(int report);

Ft8StdMsgs ft8GenStdMsgs(const Ft8StdMsgInput& in);

} // namespace AetherSDR
