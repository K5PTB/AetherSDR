#include "Ft8FalseDecodeFilter.h"

#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QStringList>

namespace AetherSDR {

Q_LOGGING_CATEGORY(lcFt8Fdr, "aether.ft8ft4", QtInfoMsg)

namespace {

// jt9's line: the SNR is the three characters after the first space, as
// WSJT-X's DecodedText::snr() reads it.
int snrOf(const QString& line)
{
    return line.mid(line.indexOf(QLatin1Char(' ')) + 1, 3).toInt();
}

bool has(const QString& s, const char* needle)
{
    return s.contains(QLatin1String(needle));
}

bool has(const QString& s, const QRegularExpression& re)
{
    return s.contains(re);
}

// Step 1 (WSJT-X: not tied to the menu item there, here to the setting):
// structurally suspect messages are only believed at SNR -12 or better.
bool step1(const QString& line, int snr)
{
    static const QRegularExpression twoP(QStringLiteral(R"((\w+)/P (\w+)/P )"));
    static const QRegularExpression twoR(QStringLiteral(R"((\w+)/R (\w+)/R )"));
    if (snr >= -12) return false;
    return has(line, "> <")                          // two hashes
        || has(line, twoP)                           // two /P calls
        || has(line, twoR)                           // two /R calls
        || (has(line, "/R ") && has(line, "?"))      // insecure /R decodes
        || (has(line, ";") && has(line, " R "));     // invalid combination
}

// Step 2, "Reduce false decodes": a higher SNR floor for rarer message shapes.
bool step2(const QString& line, int snr)
{
    static const QRegularExpression eightChars(QStringLiteral(R"(\w\w\w\w\w\w\w\w)"));
    static const QRegularExpression contest(QStringLiteral(R"(\d\d\d \d\d\d)"));
    const bool dt = has(line, "3.") || has(line, "2.");   // -1.9 < dt < 1.9
    const bool shape =
        (has(line, "/P ") && has(line, " R "))
        || (has(line, ";") && has(line, "/R "))
        || (has(line, ";") && has(line, "/P "))
        || (has(line, "<...>") && has(line, " R "))
        || (has(line, "<...>") && has(line, "/P "))
        || (has(line, "<...>") && has(line, ";"))
        || has(line, eightChars)                      // likely invalid callsigns
        || has(line, contest)                         // contest messages
        || dt;
    if (shape && snr < -15) return true;
    if ((has(line, "/R ") || has(line, " R ")) && snr < -18) return true;   // rover and contest calls
    const bool suspect = has(line, "<...>") || has(line, ";")   // unresolved hash and F/H messages
        || has(line, "? a")                                     // AP decodes of low confidence
        || has(line, "/R ") || has(line, " R ")
        || snr < -20;
    return suspect && dt;
}

QString stripSuffixes(QString s)
{
    s.replace(QLatin1Char('<'), QString()).replace(QLatin1Char('>'), QString());
    for (const char* x : {"/P", "/R", "/QRP", "/5W"}) s.replace(QLatin1String(x), QString());
    return s;
}

// The second word of the message, the "de" call (WSJT-X: DecodedText::
// deCallAndGrid): after "CQ", "DE" or "QRZ" and an optional tag such as DX.
QString deCallOf(const QString& message)
{
    QString msg = message;
    const int semi = msg.indexOf(QLatin1String("; "));
    if (semi >= 0) msg = msg.mid(semi + 2);
    const QStringList w = msg.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (w.isEmpty()) return {};
    int i = 1;
    if (w[0] == QLatin1String("CQ") || w[0] == QLatin1String("DE") || w[0] == QLatin1String("QRZ")) {
        // "CQ DX K1ABC": a tag has no digit, a call has.
        static const QRegularExpression hasDigit(QStringLiteral("\\d"));
        if (w.size() >= 3 && !w[1].contains(hasDigit) && w[2].contains(hasDigit)) i = 2;
    }
    return i < w.size() ? w[i] : QString();
}

bool plausibleCall(const QString& call)
{
    static const QRegularExpression a(QStringLiteral(R"(\w\d\w)"));
    static const QRegularExpression b(QStringLiteral(R"(\d\w\d)"));
    static const QRegularExpression c(QStringLiteral(R"(\w\w\d)"));
    const QString head = call.left(3);
    return head.contains(a) || head.contains(b) || head.contains(c);
}

// WSJT-X's ALLCALL7 stage, for SNR < -20: a call that is in neither the
// database nor a recognisable shape is not believed.
bool callsignCheck(const QString& line, const QString& allCall)
{
    // mid(24): the message part of "HHMMSS snr dt hz ~  text" (FT4: "+").
    static const QRegularExpression head(QStringLiteral(R"(^\d+\s+-?\d+\s+-?\d+\.\d+\s+\d+\s+\S+\s+)"));
    const auto m = head.match(line);
    const QString message = m.hasMatch() ? line.mid(m.capturedLength()) : line.mid(24);
    QString deCall = deCallOf(message);
    const QStringList word = stripSuffixes(message).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (word.isEmpty()) return false;

    bool notInAllCall = false;
    const bool hash = has(line, "<...>");
    if (deCall != QLatin1String("TNX") && deCall != QLatin1String("73") && deCall != QLatin1String("GL")
        && deCall != QLatin1String("HNY") && deCall != QLatin1String("TU")
        && !deCall.left(4).contains(QLatin1Char('/')) && !hash && !allCall.contains(deCall))
        notInAllCall = true;
    if (!allCall.contains(word[0])
        && !(has(line, " CQ ") || has(line, "TNX") || has(line, "...") || has(line, "HNY") || has(line, "QSY")
             || has(line, "73 ") || has(line, "GL ") || has(line, "PSE") || has(line, "/") || hash))
        notInAllCall = true;
    if (!notInAllCall) return false;

    deCall = stripSuffixes(deCall);
    if (deCall != QLatin1String("TNX") && deCall != QLatin1String("73") && deCall != QLatin1String("GL")
        && deCall != QLatin1String("HNY")
        && !(plausibleCall(deCall) || deCall.left(4).contains(QLatin1Char('/')) || hash))
        return true;
    const QString w0 = word[0];
    if (w0 != QLatin1String("CQ") && w0 != QLatin1String("TNX") && w0 != QLatin1String("73 ")
        && w0 != QLatin1String("HNY") && w0 != QLatin1String("QSY") && w0 != QLatin1String("PSE")
        && !(plausibleCall(w0) || has(line, "/") || hash))
        return true;
    return false;
}

} // namespace

QString Ft8FalseDecodeFilter::allCallPathFor(const QString& jt9Path)
{
    return QFileInfo(jt9Path).absolutePath() + QStringLiteral("/ALLCALL7.TXT");
}

bool Ft8FalseDecodeFilter::loadAllCallFor(const QString& jt9Path)
{
    if (m_tried && m_loadedFor == jt9Path) return hasAllCall();
    m_tried = true;
    m_loadedFor = jt9Path;
    m_allCall.clear();
    const QString path = allCallPathFor(jt9Path);
    QFile f(path);
    if (f.open(QIODevice::ReadOnly | QIODevice::Text))
        m_allCall = QString::fromUtf8(f.readAll());
    if (m_allCall.isEmpty())
        qCWarning(lcFt8Fdr).noquote() << "ALLCALL7.TXT not found at" << path
                                       << "- reduce false decodes runs without its callsign check";
    return hasAllCall();
}

bool Ft8FalseDecodeFilter::shouldDrop(const QString& line, bool reduceFalseDecodes, Ft8Mode mode) const
{
    const int snr = snrOf(line);
    if (step1(line, snr)) return true;
    if (!reduceFalseDecodes || mode != Ft8Mode::Ft8) return false;
    if (step2(line, snr)) return true;
    return hasAllCall() && snr < -20 && callsignCheck(line, m_allCall);
}

} // namespace AetherSDR
