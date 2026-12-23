// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8Contest.h"

#include "models/Ft8Log.h"

#include <QRegularExpression>

namespace AetherSDR {

Ft8FoxHound ft8FoxHound(const Ft8ToolConfig::Contest& c, Ft8Mode mode)
{
    if (!c.enabled || mode != Ft8Mode::Ft8) return Ft8FoxHound::None;
    if (c.selected == int(Ft8FoxHound::Fox)) return Ft8FoxHound::Fox;
    return c.selected == int(Ft8FoxHound::Hound) ? Ft8FoxHound::Hound : Ft8FoxHound::None;
}

} // namespace AetherSDR

namespace AetherSDR::Ft8Contest {

namespace {

// Configuration.cpp:227-257. The numbers are 0001 to 7999; WSJT-X's own pattern leaves out some, 0105 for one.
const QRegularExpression& rttyRe()
{
    static const QRegularExpression re(
        QStringLiteral(R"(\A(?:
           AL|AZ|AR|CA|CO|CT|DE|FL|GA
          |ID|IL|IN|IA|KS|KY|LA|ME|MD
          |MA|MI|MN|MS|MO|MT|NE|NV|NH|NJ
          |NM|NY|NC|ND|OH|OK|OR|PA|RI|SC
          |SD|TN|TX|UT|VT|VA|WA|WV|WI|WY
          |NB|NS|QC|ON|MB|SK|AB|BC|NWT|NF
          |LB|NU|YT|PEI
          |DC
          |DX
          |SCC
          |DR|FR|GD|GR|OV|ZH|ZL
          |X0[1-9]|X[1-9][0-9]
          |(?!0000)[0-7][0-9]{3}
        )\z)"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::ExtendedPatternSyntaxOption);
    return re;
}

// Configuration.cpp:262-279.
const QRegularExpression& fieldDayRe()
{
    static const QRegularExpression re(
        QStringLiteral(R"(\A(?:[1-9]|[0-2]\d|3[0-2])[A-F]\ *(?:
           AB|AK|AL|AR|AZ|BC|CO|CT|DE|EB
          |EMA|ENY|EPA|EWA|GA|GH|IA|ID
          |IL|IN|KS|KY|LA|LAX|MB|MDC|ME
          |MI|MN|MO|MS|MT|NB|NC|ND|NE|NFL
          |NH|NL|NLI|NM|NNJ|NNY|NS|NTX|NV
          |OH|OK|ONE|ONN|ONS|OR|ORG|PAC
          |PE|PR|QC|RI|SB|SC|SCV|SD|SDG
          |SF|SFL|SJV|SK|SNJ|STX|SV|TER
          |TN|UT|VA|VI|VT|WCF|WI|WMA|WNY
          |WPA|WTX|WV|WWA|WY
          |DX
        )\z)"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::ExtendedPatternSyntaxOption);
    return re;
}

QString first(const QString& s) { return s.section(QLatin1Char(' '), 0, 0); }

struct Names {
    Ft8SpecOp op;
    const char* shortName;
    const char* page;
    const char* comment;
    const char* cq;
    int nexp;
};
constexpr Names kNames[] = {
    {Ft8SpecOp::NaVhf, "NA VHF", "NA VHF Contest", "NA VHF Contest", "TEST", 1},
    {Ft8SpecOp::EuVhf, "EU VHF", "EU VHF Contest", "EU VHF Contest", "TEST", 2},
    {Ft8SpecOp::FieldDay, "Field Day", "ARRL Field Day", "ARRL Field Day", "FD", 3},
    {Ft8SpecOp::Rtty, "FT RU", "FT Roundup messages", "FT Roundup messages", "RU", 4},
    {Ft8SpecOp::WwDigi, "WW Digi", "WW Digi Contest", "WW Digi Contest", "WW", 1},
    {Ft8SpecOp::ArrlDigi, "ARRL Digi", "ARRL Digi Contest", "ARRL Digi Contest", "TEST", 1},
};
constexpr Names kNone = {Ft8SpecOp::None, "", "", "", "", 0};

const Names& names(Ft8SpecOp op)
{
    for (const Names& n : kNames) {
        if (n.op == op) return n;
    }
    return kNone;
}

} // namespace

Ft8SpecOp fromId(int id) { return names(Ft8SpecOp(id)).op; }

Ft8SpecOp activity(const Ft8ToolConfig::Contest& c) { return c.enabled ? fromId(c.selected) : Ft8SpecOp::None; }

const QList<Ft8SpecOp>& all()
{
    static const QList<Ft8SpecOp> l = [] {
        QList<Ft8SpecOp> ops;
        for (const Names& n : kNames) ops.append(n.op);
        return ops;
    }();
    return l;
}

QString shortName(Ft8SpecOp op) { return QString::fromLatin1(names(op).shortName); }
QString pageName(Ft8SpecOp op) { return QString::fromLatin1(names(op).page); }
QString commentName(Ft8SpecOp op) { return QString::fromLatin1(names(op).comment); }
QString cqWord(Ft8SpecOp op) { return QString::fromLatin1(names(op).cq); }
int nexpDecode(Ft8SpecOp op) { return names(op).nexp; }

bool startsWithTx2(Ft8SpecOp op) { return op != Ft8SpecOp::None && op != Ft8SpecOp::EuVhf; }

bool usesSerial(Ft8SpecOp op, const QString& rttyExchange)
{
    return op == Ft8SpecOp::EuVhf
        || (op == Ft8SpecOp::Rtty && (rttyExchange == QLatin1String("DX") || rttyExchange == QLatin1String("#")));
}

int maxSerial(Ft8SpecOp op) { return op == Ft8SpecOp::EuVhf ? 2047 : 4095; }

bool validRttyExchange(const QString& text) { return rttyRe().match(text).hasMatch(); }
bool validFieldDayExchange(const QString& text) { return fieldDayRe().match(text).hasMatch(); }

QString normalizeFieldDayExchange(const QString& in)
{
    QString text = in.toUpper();
    static const QRegularExpression cls(QStringLiteral("[A-H]"));
    const qsizetype pos = text.indexOf(cls);
    if (pos >= 0 && text.size() >= pos + 2 && text.at(pos + 1) != QLatin1Char(' '))
        text.insert(pos + 1, QLatin1Char(' '));
    return text;
}

LogFields logFields(Ft8SpecOp op, const QString& myGrid, const QString& hisGridIn, const QString& xSentIn,
                    const QString& xRcvdIn, const QString& rptSentIn, const QString& rptRcvdIn, bool zz00)
{
    LogFields f;
    f.xSent = xSentIn;
    f.xRcvd = xRcvdIn;
    f.rptSent = rptSentIn;
    f.rptRcvd = rptRcvdIn;
    f.hisGrid = hisGridIn;
    // 10556: for the exchange only; the Log QSO window fills its own grid field.
    const QString his = zz00 && hisGridIn.isEmpty() ? QStringLiteral("ZZ00") : hisGridIn;
    switch (op) {
    case Ft8SpecOp::NaVhf:
    case Ft8SpecOp::WwDigi:
    case Ft8SpecOp::ArrlDigi:
        f.xSent = myGrid.left(4);
        f.xRcvd = his.left(4);
        break;
    case Ft8SpecOp::EuVhf: {
        f.rptSent = first(xSentIn).left(2);
        f.rptRcvd = first(xRcvdIn).left(2);
        const QStringList w = xRcvdIn.split(QLatin1Char(' '));
        if (w.size() >= 2) f.hisGrid = w.at(1);
        break;
    }
    case Ft8SpecOp::FieldDay:
    case Ft8SpecOp::Rtty:
        f.rptSent = first(xSentIn);
        f.rptRcvd = first(xRcvdIn);
        break;
    case Ft8SpecOp::None: break;
    }
    return f;
}

void finalizeQso(Ft8LogQso& q)
{
    const Ft8SpecOp op = q.contest;
    if (op == Ft8SpecOp::None) return;
    q.xSent = q.xSent.simplified().toUpper();
    q.xRcvd = q.xRcvd.simplified().toUpper();
    if (op == Ft8SpecOp::NaVhf || op == Ft8SpecOp::WwDigi) {
        if (!q.xRcvd.isEmpty() && q.grid != q.xRcvd) q.grid = q.xRcvd;
    }
    if (op == Ft8SpecOp::Rtty && !q.xSent.isEmpty() && !q.xRcvd.isEmpty()) {
        const QStringList sent = q.xSent.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        const QStringList rcvd = q.xRcvd.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (!sent.isEmpty() && (q.rptSent.isEmpty() || !q.xSent.contains(q.rptSent + QLatin1Char(' ')))) q.rptSent = sent.at(0);
        if (!rcvd.isEmpty() && (q.rptRcvd.isEmpty() || !q.xRcvd.contains(q.rptRcvd + QLatin1Char(' ')))) q.rptRcvd = rcvd.at(0);
    }
}

QString commentsFor(Ft8SpecOp op, const Ft8ToolConfig::Contest& c, const Ft8ToolConfig::Logging& l,
                    const QString& current)
{
    if (!l.contestInComments || l.reportInComments || l.remember.saveComments) return current;
    if (op == Ft8SpecOp::None) {                                                                // 340-349
        return ft8FoxHound(c, Ft8Mode::Ft8) == Ft8FoxHound::Hound ? QStringLiteral("F/H mode") : QString();
    }
    if (!c.individualContestName) return commentName(op);                                       // 304-338
    return c.contestName.isEmpty() ? current : c.contestName + QStringLiteral(" Contest");      // 296-303
}

} // namespace AetherSDR::Ft8Contest
