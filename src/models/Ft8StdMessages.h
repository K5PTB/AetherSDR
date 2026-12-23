// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, transmit: the standard messages Tx1 to Tx6 for a QSO, as WSJT-X 3.0.2's MainWindow::genStdMsgs and
// genCQMsg make them for FT8 and FT4 (widgets/mainwindow.cpp:9564-9783, 9466-9527), with the contests' exchanges.
//
// Tx1 reply with grid        Tx2 report        Tx3 R+report
// Tx4 RR73 (or RRR)          Tx5 73            Tx6 CQ
//
// The strings are exactly what WSJT-X puts in its Tx boxes (upper case, and a
// trailing space where WSJT-X leaves one, e.g. Tx1 with an empty grid). The
// encoder normalizes whitespace before packing.
//
// genStdMsgs returns at line 9723 for the 77-bit modes, before the "type 2 compound callsign" choices: FT8 and FT4
// send compound calls as type 4 messages with a <hashed> call.
//
// One deliberate difference: with an empty My Call every message is empty. WSJT-X would make texts with a blank call.

#include "models/Ft8Contest.h"

#include <QRegularExpression>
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
    // The contest. `myGrid` is then the whole grid: EU VHF sends 6 characters.
    Ft8SpecOp contest = Ft8SpecOp::None;
    QString fieldDayExchange;       // "6A SNJ"
    QString rttyExchange;           // "NJ", "DX", "#"
    int serial = 1;                 // EU VHF, and FT Roundup with "DX" or "#"
    QString cqName;                 // after CQ in place of the contest's own word; empty: that word
    bool tuMessage = false;         // FT Roundup in FT4: "TU; " before Tx3 (9657-9666); the sequencer knows when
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
// What may follow CQ in a standard message: 1 to 4 letters, or 3 digits.
inline bool ft8IsCqWord(const QString& word)
{
    static const QRegularExpression re(QStringLiteral("^(?:[A-Z]{1,4}|[0-9]{3})$"));
    return re.match(word).hasMatch();
}

// "%+2.2d": -12, +05, -05, +00.
QString ft8FormatReport(int report);

Ft8StdMsgs ft8GenStdMsgs(const Ft8StdMsgInput& in);

} // namespace AetherSDR
