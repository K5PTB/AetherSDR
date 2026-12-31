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

void Ft8QsoGen::setCqTypeFromTx6(const QString& tx6Text)
{
    m_cqType = ft8CqTypeFromText(tx6Text.toUpper());
}

bool Ft8QsoGen::cqWordAllowed() const
{
    return elideTx1Allowed() && Ft8Contest::activity(m_contest) == Ft8SpecOp::None;
}

void Ft8QsoGen::setCqWord(const QString& word)
{
    m_cqType = cqWordAllowed() && ft8IsCqWord(word) ? QStringLiteral("CQ ") + word : QStringLiteral("CQ");
}

bool Ft8QsoGen::elideTx1Allowed() const
{
    return !m_myCall.isEmpty() && ft8IsStdCall(m_myCall);
}

void Ft8QsoGen::serialLogged(const QString& call)
{
    if (ft8BaseCallsign(call.trimmed().toUpper()) == m_serialCall) m_serialCall.clear();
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
    m.contest = Ft8Contest::activity(m_contest);
    m.fieldDayExchange = m_contest.fieldDayExchange;
    m.rttyExchange = m_contest.rttyExchange;
    if (const QString his = ft8BaseCallsign(in.dxCall.trimmed().toUpper()); his.isEmpty() || his != m_serialCall) {
        m_serialCall = his;
        m_serialGiven = m_serial;
    }
    m.serial = m_serialGiven;
    if (m_contest.individualContestName) m.cqName = m_contest.contestName;
    m.tuMessage = in.tuMessage;
    const Ft8StdMsgs out = ft8GenStdMsgs(m);
    m_lastCallsign = out.lastCallsign;

    Ft8QsoTxSet set;
    set.tx = out.tx;
    if (out.tx5Updated && !m_signOff.isEmpty() && m.contest == Ft8SpecOp::None) set.tx[4] = m_signOff;
    set.tx1Enabled = m_tx1Enabled;
    set.keepTx5 = !out.tx5Updated && !(in.unconditional && in.dxCall.trimmed().isEmpty());
    return set;
}

} // namespace AetherSDR
