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

bool Ft8QsoGen::elideTx1Allowed() const
{
    return !m_myCall.isEmpty() && ft8IsStdCall(m_myCall);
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
    const Ft8StdMsgs out = ft8GenStdMsgs(m);
    m_lastCallsign = out.lastCallsign;

    Ft8QsoTxSet set;
    set.tx = out.tx;
    set.tx1Enabled = m_tx1Enabled;
    set.keepTx5 = !out.tx5Updated && !(in.unconditional && in.dxCall.trimmed().isEmpty());
    return set;
}

} // namespace AetherSDR
