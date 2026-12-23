// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8Contest.h"

#include "models/Ft8Log.h"

#include <QRegularExpression>

namespace AetherSDR::Ft8Contest {

namespace {

// Configuration.cpp:227-257.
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
          |[0][0][0][1-9]
          |[0][0-9][1-9][0-9]
          |[1-7][0-9][0-9][0-9]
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

QString first(const QString& s)
{
    const QStringList w = s.split(QLatin1Char(' '));      // QString::split(" ").at(0): the whole string when empty
    return w.value(0);
}

} // namespace

Ft8SpecOp fromId(int id)
{
    switch (id) {
    case 1: return Ft8SpecOp::NaVhf;
    case 2: return Ft8SpecOp::EuVhf;
    case 3: return Ft8SpecOp::FieldDay;
    case 4: return Ft8SpecOp::Rtty;
    case 5: return Ft8SpecOp::WwDigi;
    case 6: return Ft8SpecOp::Fox;
    case 7: return Ft8SpecOp::Hound;
    case 8: return Ft8SpecOp::ArrlDigi;
    default: return Ft8SpecOp::None;
    }
}

Ft8SpecOp activity(const Ft8ToolConfig::Contest& c)
{
    return c.enabled ? fromId(c.selected) : Ft8SpecOp::None;
}

const QList<Ft8SpecOp>& all()
{
    static const QList<Ft8SpecOp> l = {Ft8SpecOp::NaVhf, Ft8SpecOp::EuVhf, Ft8SpecOp::FieldDay, Ft8SpecOp::Rtty,
                                       Ft8SpecOp::WwDigi, Ft8SpecOp::ArrlDigi};
    return l;
}

bool isContest(Ft8SpecOp op)
{
    return op != Ft8SpecOp::None && op != Ft8SpecOp::Fox && op != Ft8SpecOp::Hound;
}

Ft8SpecOp forMode(Ft8SpecOp op, bool ft4)
{
    return ft4 && isFoxHound(op) ? Ft8SpecOp::None : op;
}

QString indicatorText(Ft8SpecOp op)
{
    switch (op) {
    case Ft8SpecOp::Fox: return QStringLiteral("Fox");           // 11051-11056
    case Ft8SpecOp::Hound: return QStringLiteral("Hound");       // 11086
    case Ft8SpecOp::NaVhf: return QStringLiteral("NA VHF");
    case Ft8SpecOp::EuVhf: return QStringLiteral("EU VHF");
    case Ft8SpecOp::FieldDay: return QStringLiteral("Field Day");
    case Ft8SpecOp::Rtty: return QStringLiteral("FT RU");
    case Ft8SpecOp::WwDigi: return QStringLiteral("WW Digi");
    case Ft8SpecOp::ArrlDigi: return QStringLiteral("ARRL Digi");
    case Ft8SpecOp::None: break;
    }
    return {};
}

QString pageName(Ft8SpecOp op)
{
    switch (op) {
    case Ft8SpecOp::Fox: return QStringLiteral("Fox");
    case Ft8SpecOp::Hound: return QStringLiteral("Hound");
    case Ft8SpecOp::NaVhf: return QStringLiteral("NA VHF");
    case Ft8SpecOp::EuVhf: return QStringLiteral("EU VHF Contest");
    case Ft8SpecOp::FieldDay: return QStringLiteral("ARRL Field Day");
    case Ft8SpecOp::Rtty: return QStringLiteral("FT Roundup messages");
    case Ft8SpecOp::WwDigi: return QStringLiteral("WW Digi Contest");
    case Ft8SpecOp::ArrlDigi: return QStringLiteral("ARRL Digi Contest");
    case Ft8SpecOp::None: break;
    }
    return {};
}

QString commentName(Ft8SpecOp op)
{
    switch (op) {
    case Ft8SpecOp::Hound: return QStringLiteral("F/H mode");      // logqso.cpp:340-346 (SuperFox's "SF/H mode" is out)
    case Ft8SpecOp::Fox: break;
    case Ft8SpecOp::NaVhf: return QStringLiteral("NA VHF Contest");
    case Ft8SpecOp::EuVhf: return QStringLiteral("EU VHF Contest");
    case Ft8SpecOp::FieldDay: return QStringLiteral("ARRL Field Day");
    case Ft8SpecOp::Rtty: return QStringLiteral("FT Roundup messages");
    case Ft8SpecOp::WwDigi: return QStringLiteral("WW Digi Contest");
    case Ft8SpecOp::ArrlDigi: return QStringLiteral("ARRL Digi Contest");
    case Ft8SpecOp::None: break;
    }
    return {};
}

QString cqWord(Ft8SpecOp op)
{
    switch (op) {
    case Ft8SpecOp::Fox:
    case Ft8SpecOp::Hound: break;
    case Ft8SpecOp::NaVhf:
    case Ft8SpecOp::EuVhf:
    case Ft8SpecOp::ArrlDigi: return QStringLiteral("TEST");
    case Ft8SpecOp::FieldDay: return QStringLiteral("FD");
    case Ft8SpecOp::Rtty: return QStringLiteral("RU");
    case Ft8SpecOp::WwDigi: return QStringLiteral("WW");
    case Ft8SpecOp::None: break;
    }
    return {};
}

int nexpDecode(Ft8SpecOp op, bool singleDecode)
{
    int n = 0;
    switch (op) {
    case Ft8SpecOp::NaVhf:
    case Ft8SpecOp::WwDigi:
    case Ft8SpecOp::ArrlDigi: n = 1; break;
    case Ft8SpecOp::EuVhf: n = 2; break;
    case Ft8SpecOp::FieldDay: n = 3; break;
    case Ft8SpecOp::Rtty: n = 4; break;
    case Ft8SpecOp::Fox: n = 6; break;
    case Ft8SpecOp::Hound: n = 7; break;
    case Ft8SpecOp::None: break;
    }
    return singleDecode ? n + 32 : n;
}

bool startsWithTx2(Ft8SpecOp op)
{
    return isContest(op) && op != Ft8SpecOp::EuVhf;
}

bool usesSerial(Ft8SpecOp op, const QString& rttyExchange)
{
    return op == Ft8SpecOp::EuVhf
        || (op == Ft8SpecOp::Rtty && (rttyExchange == QLatin1String("DX") || rttyExchange == QLatin1String("#")));
}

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
    f.hisGrid = hisGridIn == QLatin1String("....") ? QString() : hisGridIn;
    // :10556: an empty grid becomes ZZ00 for the exchange only; the dialog's grid is judged again by the dialog.
    QString his = hisGridIn;
    if (zz00 && his.isEmpty() && isContest(op)) his = QStringLiteral("ZZ00");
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
    case Ft8SpecOp::Fox:
    case Ft8SpecOp::Hound:
    case Ft8SpecOp::None: break;
    }
    return f;
}

bool finalizeQso(Ft8SpecOp op, Ft8LogQso& q, QString* error)
{
    if (!isContest(op)) return true;        // logqso.cpp:407: only the contests are validated
    if (op == Ft8SpecOp::NaVhf || op == Ft8SpecOp::WwDigi) {
        if (!q.xRcvd.isEmpty() && q.grid != q.xRcvd) q.grid = q.xRcvd;
    }
    if (op == Ft8SpecOp::Rtty && !q.xSent.isEmpty() && !q.xRcvd.isEmpty()) {
        const QStringList sent = q.xSent.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        const QStringList rcvd = q.xRcvd.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (!sent.isEmpty() && (q.rptSent.isEmpty() || !q.xSent.contains(q.rptSent + QLatin1Char(' ')))) q.rptSent = sent.at(0);
        if (!rcvd.isEmpty() && (q.rptRcvd.isEmpty() || !q.xRcvd.contains(q.rptRcvd + QLatin1Char(' ')))) q.rptRcvd = rcvd.at(0);
    }
    if (q.xSent.isEmpty() || q.xRcvd.isEmpty()) {
        if (error) *error = QObject::tr("Invalid QSO Data: check the exchange sent and received");
        return false;
    }
    return true;
}

QString commentsFor(Ft8SpecOp op, const Ft8ToolConfig::Contest& c, const Ft8ToolConfig::Logging& l,
                    const QString& current)
{
    if (!l.specOpInComments || l.reportInComments || l.remember.saveComments) return current;
    if (op == Ft8SpecOp::None) return QString();     // :346-349
    if (op == Ft8SpecOp::Fox) return current;        // :297: no contest comment (and none of Fox's own)
    if (op == Ft8SpecOp::Hound) return commentName(op);   // :340-346
    if (c.individualContestName && !c.contestName.isEmpty()) return c.contestName + QStringLiteral(" Contest");   // :296-303
    if (!c.individualContestName) return commentName(op);                                                         // :304-338
    return current;
}

} // namespace AetherSDR::Ft8Contest
