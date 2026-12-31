// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, transmit: the join between the QSO sequencer's Generator and
// ft8GenStdMsgs. It owns what genStdMsgs reads from the main window besides the sequencer's own
// inputs: My Call, My Grid, the CQ type (m_CQtype), the base call Tx5 was last made for
// (m_lastCallsign, mainwindow.cpp:9712-9720) and whether Tx1 is elided (ui->tx1->isEnabled()).
// Pure: no widgets, no radio.

#include "models/Ft8Contest.h"
#include "models/Ft8QsoSequencer.h"
#include "models/Ft8ToolConfig.h"

#include <QString>

namespace AetherSDR {

class Ft8QsoGen {
public:
    void setStation(const QString& myCall, const QString& myGrid);
    // The Special Operating Activity page, and the serial number box.
    void setContest(const Ft8ToolConfig::Contest& contest) { m_contest = contest; }
    // The next number. The station in DX Call keeps the one its messages were first made with, whatever is logged
    // meanwhile; `now`, the operator typed it: that station gets it too.
    void setSerial(int serial, bool now)
    {
        m_serial = serial;
        if (now) m_serialCall.clear();
    }
    void serialLogged(const QString& call);   // its number is used: another QSO with it takes the next
    // The Tx6 text, as on_tx6_editingFinished reads it (mainwindow.cpp:10075).
    void setCqTypeFromTx6(const QString& tx6Text);
    const QString& cqType() const { return m_cqType; }
    // The word after CQ, from the CQ field: empty for a plain CQ. A call that does not pack as a standard one leaves no
    // room for a word, and a contest sends its own.
    void setCqWord(const QString& word);
    bool cqWordAllowed() const;
    // The sign-off that replaces "<his> <mine> 73" in Tx5 (Ft8ToolConfig::Transmit::tx5Text). Not in a contest.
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
    Ft8ToolConfig::Contest m_contest;
    int m_serial = 1;
    QString m_serialCall;   // the base call that has m_serialGiven
    int m_serialGiven = 1;
};

} // namespace AetherSDR
