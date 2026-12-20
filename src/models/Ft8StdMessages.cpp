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
    const QString myGridFull = in.myGrid.trimmed().toUpper();
    const QString myGrid = myGridFull.left(4);
    if (myCall.isEmpty()) return out;

    // genCQMsg (9466-9527): Tx6.
    if (!myGrid.isEmpty()) {
        out.tx[5] = ft8IsStdCall(myCall) ? QStringLiteral("%1 %2 %3").arg(in.cqType, myCall, myGrid)
                                         : QStringLiteral("%1 %2").arg(in.cqType, myCall);
        out.tx[5] = out.tx[5].toUpper();
        // 9505-9526: an activity puts its word after CQ ("CQ TEST", "CQ FD", "CQ RU", "CQ WW", or the contest
        // name). A modifier such as DX is dropped, as there: the message is rebuilt from the call and the grid.
        if (Ft8Contest::isContest(in.specOp) && ft8IsStdCall(myCall)) {
            const QStringList tlist = out.tx[5].split(QLatin1Char(' '));
            const QString cqStr = in.individualContestName ? in.contestName.toUpper()
                                                           : Ft8Contest::cqWord(in.specOp);
            if (tlist.value(1) == myCall)
                out.tx[5] = QStringLiteral("CQ %1 %2 %3").arg(cqStr, tlist.value(1), tlist.value(2));
            else if (tlist.value(2) == myCall)
                out.tx[5] = QStringLiteral("CQ %1 %2 %3").arg(cqStr, tlist.value(2), tlist.value(3));
        }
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

    // 9617-9657: the report, or what the activity sends in its place.
    const QString rpt = ft8FormatReport(in.report);
    QString sent = rpt;
    int nn = (in.report + 36) / 6;                                    // 9619-9623
    if (nn < 2) nn = 2;
    if (nn > 9) nn = 9;
    const QString rst = QStringLiteral("5") + QString::number(nn) + QStringLiteral("9 ");
    const QString rs = rst.left(2);
    switch (in.specOp) {
    case Ft8SpecOp::NaVhf:
    case Ft8SpecOp::WwDigi:
    case Ft8SpecOp::ArrlDigi: sent = myGrid; break;                   // 9633-9636
    case Ft8SpecOp::FieldDay: sent = in.fieldDayExchange; break;      // 9637
    case Ft8SpecOp::Rtty: {                                           // 9638-9648
        sent = rst + in.rttyExchange;
        if (in.rttyExchange == QLatin1String("DX") || in.rttyExchange == QLatin1String("#"))
            sent = rst + QStringLiteral("%1").arg(in.serial, 4, 10, QLatin1Char('0'));
        break;
    }
    case Ft8SpecOp::EuVhf: {                                          // 9649-9654
        const QString t0s = hisCall + " " + myCall + " ";
        const QStringList parts = t0s.split(QLatin1Char(' '));
        t = "<" + parts.at(0) + "> <" + parts.at(1) + "> ";
        sent = rs + QStringLiteral("%1 ").arg(in.serial, 4, 10, QLatin1Char('0')) + myGridFull;
        break;
    }
    case Ft8SpecOp::Fox:
    case Ft8SpecOp::Hound:
    case Ft8SpecOp::None: break;
    }
    out.tx[1] = (t + sent).toUpper();                                 // 9655
    out.tx[2] = sent == rpt ? (t + "R" + sent).toUpper()              // 9656-9657
                            : (t + "R " + sent).toUpper();
    // 9658-9666: FT4 FT Roundup, a double-click right after RR73: "TU; " thanks the last station.
    if (in.tuMessage && in.specOp == Ft8SpecOp::Rtty) out.tx[2] = "TU; " + out.tx[2];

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
