// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8StdMessages.h"

#include <QRegularExpression>

namespace AetherSDR {

QString ft8BaseCallsign(const QString& callsign)
{
    QString call = callsign;
    const int slash = call.indexOf('/');
    if (slash >= 0) {
        const int rightSize = call.size() - slash - 1;
        call = rightSize >= slash ? call.mid(slash + 1) : call.left(slash);
    }
    return call.toUpper();
}

bool ft8IsStdCall(const QString& call)
{
    static const QRegularExpression re(
        R"(^\s*([A-Z]{0,2}|[A-Z][0-9]|[0-9][A-Z])([0-9][A-Z]{0,3})(/R|/P)?\s*$)",
        QRegularExpression::CaseInsensitiveOption);
    return re.match(call).hasMatch();
}

QString ft8CqTypeFromText(const QString& tx6Text)
{
    const QString t = tx6Text.toUpper();
    QString type = QStringLiteral("CQ");
    if (t.indexOf(' ') > 0) {
        const QString word = t.split(' ').at(1);
        static const QRegularExpression az4("^[A-Z]{1,4}$");
        static const QRegularExpression nn3("^[0-9]{1,3}$");
        if (word.size() <= 4 && word.contains(az4)) type = "CQ " + word;
        if (word.size() <= 3 && word.contains(nn3)) type = "CQ " + word;
    }
    return type;
}

QString ft8FormatReport(int report)
{
    return QString::asprintf("%+2.2d", report);
}

Ft8StdMsgs ft8GenStdMsgs(const Ft8StdMsgInput& in)
{
    Ft8StdMsgs out;
    out.lastCallsign = in.lastCallsign;
    const QString myCall = in.myCall.trimmed().toUpper();
    const QString hisCall = in.dxCall.trimmed().toUpper();
    const QString wholeGrid = in.myGrid.trimmed().toUpper();
    const QString myGrid = wholeGrid.left(4);
    if (myCall.isEmpty()) return out;

    // genCQMsg (9466-9527): Tx6.
    if (!myGrid.isEmpty()) {
        out.tx[5] = ft8IsStdCall(myCall) ? QStringLiteral("%1 %2 %3").arg(in.cqType, myCall, myGrid)
                                         : QStringLiteral("%1 %2").arg(in.cqType, myCall);
        // 9505-9526: a contest's word replaces what followed CQ, "DX" for one.
        if (in.contest != Ft8SpecOp::None && ft8IsStdCall(myCall)) {
            const QString word = in.cqName.isEmpty() ? Ft8Contest::cqWord(in.contest) : in.cqName;
            out.tx[5] = QStringLiteral("CQ %1 %2 %3").arg(word, myCall, myGrid);
        }
        out.tx[5] = out.tx[5].toUpper();
    }

    if (hisCall.isEmpty()) {                         // 9570-9577
        out.isCq = true;
        return out;
    }

    const QString baseCall = ft8BaseCallsign(myCall);
    const QString hisBase = ft8BaseCallsign(hisCall);
    const bool bMyCall = ft8IsStdCall(myCall);
    const bool bHisCall = ft8IsStdCall(hisCall);

    QString t0 = hisBase + " " + baseCall + " ";                      // 9597
    const QString t0a = "<" + hisCall + "> " + myCall + " ";          // 9603
    const QString t0b = hisCall + " <" + myCall + "> ";               // 9604
    if (bHisCall && bMyCall) t0 = hisCall + " " + myCall + " ";       // 9601

    // Tx1 (9606-9609, 9640-9647)
    QString tx1 = t0 + myGrid;
    if (!bMyCall) tx1 = t0a;
    // 77-bit block, t carries the prefix Tx2 / Tx3 use (9636-9655).
    QString t = t0;
    if (!bMyCall) {
        t = t0b;
        tx1 = t0a;
    }
    if (!bHisCall) {
        t = t0a;
        tx1 = t0a + myGrid;
    }
    out.tx[0] = tx1.toUpper();

    // 9617-9666: the report, or a contest's exchange in its place.
    QString exchange;
    const QString rs = QStringLiteral("5%1").arg(qBound(2, (in.report + 36) / 6, 9));
    const auto serial = [&in] { return QStringLiteral("%1").arg(in.serial, 4, 10, QLatin1Char('0')); };
    switch (in.contest) {
    case Ft8SpecOp::NaVhf:
    case Ft8SpecOp::WwDigi:
    case Ft8SpecOp::ArrlDigi: exchange = myGrid; break;
    case Ft8SpecOp::FieldDay: exchange = in.fieldDayExchange; break;
    case Ft8SpecOp::Rtty:
        exchange = rs + QStringLiteral("9 ")
                   + (Ft8Contest::usesSerial(in.contest, in.rttyExchange) ? serial() : in.rttyExchange);
        break;
    case Ft8SpecOp::EuVhf:
        t = QStringLiteral("<%1> <%2> ").arg(hisCall, myCall);
        exchange = rs + serial() + QLatin1Char(' ') + wholeGrid;
        break;
    case Ft8SpecOp::None: break;
    }
    const QString rpt = ft8FormatReport(in.report);
    out.tx[1] = (t + (exchange.isEmpty() ? rpt : exchange)).toUpper();                    // 9655
    out.tx[2] = (t + (exchange.isEmpty() ? "R" + rpt : "R " + exchange)).toUpper();       // 9656
    if (in.tuMessage && in.contest == Ft8SpecOp::Rtty) out.tx[2].prepend(QStringLiteral("TU; "));

    const QString closing = in.sendRR73 ? "RR73" : "RRR";
    QString tx4 = t0 + closing;                                       // 9699
    if (!bHisCall && bMyCall) tx4 = hisCall + " <" + myCall + "> " + closing;
    if (bHisCall && !bMyCall) tx4 = "<" + hisCall + "> " + myCall + " " + closing;
    out.tx[3] = tx4.toUpper();

    QString tx5 = t0 + "73";                                          // 9706
    if (!bHisCall && bMyCall) tx5 = hisCall + " <" + myCall + "> 73";
    if (bHisCall && !bMyCall) tx5 = "<" + hisCall + "> " + myCall + " 73";
    if (in.unconditional || hisBase != in.lastCallsign || in.lastCallsign.isEmpty()) {
        out.tx[4] = tx5.toUpper();
        out.tx5Updated = true;
        out.lastCallsign = hisBase;
    }
    return out;
}

} // namespace AetherSDR
