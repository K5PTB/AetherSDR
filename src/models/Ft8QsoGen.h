// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, transmit: the join between the QSO sequencer's Generator and
// ft8GenStdMsgs. It owns what genStdMsgs reads from the main window besides the sequencer's own
// inputs: My Call, My Grid, the CQ type (m_CQtype), the base call Tx5 was last made for
// (m_lastCallsign, mainwindow.cpp:9712-9720) and whether Tx1 is elided (ui->tx1->isEnabled()).
// Pure: no widgets, no radio.

#include "models/Ft8QsoSequencer.h"

#include <QString>

namespace AetherSDR {

class Ft8QsoGen {
public:
    void setStation(const QString& myCall, const QString& myGrid);
    // The Tx6 text, as on_tx6_editingFinished reads it (mainwindow.cpp:10075).
    void setCqTypeFromTx6(const QString& tx6Text);
    const QString& cqType() const { return m_cqType; }
    // The word after CQ, from the CQ field: empty for a plain CQ. A call that does not pack as a standard one leaves no
    // room for a word.
    void setCqWord(const QString& word);
    bool cqWordAllowed() const;
    // The sign-off that replaces "<his> <mine> 73" in Tx5.
    void setSignOff(const QString& text) { m_signOff = text; }

    void setTx1Enabled(bool on) { m_tx1Enabled = on; }
    bool tx1Enabled() const { return m_tx1Enabled; }
    // elide_tx1_not_allowed (mainwindow.cpp:8662): a call that does not pack as a standard one must
    // keep Tx1, because Tx1 is the message that carries it. WSJT-X's shortList() prefix test is a JT65 matter.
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
    QString m_signOff;
    bool m_tx1Enabled = true;
};

} // namespace AetherSDR
