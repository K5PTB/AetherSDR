// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8QsoGen.h"

#include "models/Ft8StdMessages.h"

namespace AetherSDR {

void Ft8QsoGen::setStation(const QString& myCall, const QString& myGrid)
{
    m_myCall = myCall.trimmed().toUpper();
    m_myGrid = myGrid.trimmed().toUpper();
}

void Ft8QsoGen::setContest(const Ft8ToolConfig::Contest& contest)
{
    m_specOp = Ft8Contest::activity(contest);
    m_fieldDayExchange = contest.fieldDayExchange.trimmed().toUpper();
    m_rttyExchange = contest.rttyExchange.trimmed().toUpper();
    m_contestName = contest.contestName.trimmed().toUpper();
    m_individualContestName = contest.individualContestName;
}

void Ft8QsoGen::setCqTypeFromTx6(const QString& tx6Text)
{
    m_cqType = ft8CqTypeFromText(tx6Text.toUpper());
}

bool Ft8QsoGen::elideTx1Allowed() const
{
    return !m_myCall.isEmpty() && ft8IsStdCall(m_myCall) && m_specOp != Ft8SpecOp::Hound;
}

Ft8QsoTxSet Ft8QsoGen::generate(const Ft8QsoGenInput& in)
{
    Ft8StdMsgInput m;
    m.myCall = m_myCall;
    m.myGrid = m_myGrid;
    m.dxCall = in.dxCall;
    m.report = in.report;
    m.sendRR73 = in.sendRR73;
    m.cqType = m_cqType;
    m.unconditional = in.unconditional;
    m.lastCallsign = m_lastCallsign;
    m.specOp = m_specOp;
    m.fieldDayExchange = m_fieldDayExchange;
    m.rttyExchange = m_rttyExchange;
    m.serial = m_serial;
    m.contestName = m_contestName;
    m.individualContestName = m_individualContestName;
    m.tuMessage = in.tuMessage;
    const Ft8StdMsgs out = ft8GenStdMsgs(m);
    m_lastCallsign = out.lastCallsign;

    Ft8QsoTxSet set;
    set.tx = out.tx;
    set.tx1Enabled = m_tx1Enabled;
    set.keepTx5 = !out.tx5Updated && !(in.unconditional && in.dxCall.trimmed().isEmpty());
    return set;
}

} // namespace AetherSDR
