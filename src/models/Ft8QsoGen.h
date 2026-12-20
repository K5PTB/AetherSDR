// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit: the join between the QSO sequencer's Generator and
// ft8GenStdMsgs. It owns what genStdMsgs reads from the main window besides the sequencer's own
// inputs: My Call, My Grid, the CQ type (m_CQtype), the base call Tx5 was last made for
// (m_lastCallsign, mainwindow.cpp:9712-9720) and whether Tx1 is elided (ui->tx1->isEnabled()).
// Pure: no widgets, no radio.

#include "models/Ft8Contest.h"
#include "models/Ft8PocConfig.h"
#include "models/Ft8QsoSequencer.h"

#include <QString>

namespace AetherSDR {

class Ft8QsoGen {
public:
    void setStation(const QString& myCall, const QString& myGrid);
    // The Special Operating Activity page and the serial number box (sbSerialNumber).
    void setContest(const Ft8PocConfig::Contest& contest);
    // The activity in force (item 15: Fox and Hound are FT8 only, so in FT4 it is None whatever the page says).
    void setActivity(Ft8SpecOp op) { m_specOp = op; }
    void setSerial(int serial) { m_serial = serial; }
    Ft8SpecOp specOp() const { return m_specOp; }
    // The Tx6 text, as on_tx6_editingFinished reads it (mainwindow.cpp:10075).
    void setCqTypeFromTx6(const QString& tx6Text);
    const QString& cqType() const { return m_cqType; }

    void setTx1Enabled(bool on) { m_tx1Enabled = on; }
    bool tx1Enabled() const { return m_tx1Enabled; }
    // elide_tx1_not_allowed (mainwindow.cpp:8662): a call that does not pack as a standard one must
    // keep Tx1, because Tx1 is the message that carries it, and so must a Hound (8671: it calls with Tx1 and
    // answers with Tx3). Shortened: WSJT-X's shortList() prefix test is a type 2 / JT65 matter and does not
    // apply to the 77-bit modes.
    bool elideTx1Allowed() const;

    const QString& lastCallsign() const { return m_lastCallsign; }

    // What the sequencer calls where WSJT-X calls genStdMsgs. keepTx5 is "Tx5 was not rewritten":
    // not when an unconditional rewrite has no DX call, which clears Tx5 (9573).
    Ft8QsoTxSet generate(const Ft8QsoGenInput& in);

private:
    QString m_myCall;
    QString m_myGrid;
    QString m_cqType = QStringLiteral("CQ");
    QString m_lastCallsign;
    bool m_tx1Enabled = true;
    Ft8SpecOp m_specOp = Ft8SpecOp::None;
    QString m_fieldDayExchange;
    QString m_rttyExchange;
    QString m_contestName;
    bool m_individualContestName = false;
    int m_serial = 1;
};

} // namespace AetherSDR
